//===- DesignDatabaseRelations.cpp - Relations and indexes ----------------===//
//
// DatabaseValidator's sections for the relation table, what it proves, and
// the relation and name indexes.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

namespace {

bool isWholePortConnection(const uint8_t *port, const uint8_t *canonical) {
  uint32_t canonicalKind = recordKind(canonical);
  if (recordKind(port) != TALOS_RT_DESIGN_RECORD_PORT ||
      (read32(port + 4) & TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE) == 0 ||
      (canonicalKind != TALOS_RT_DESIGN_RECORD_STORAGE &&
       canonicalKind != TALOS_RT_DESIGN_RECORD_NET) ||
      read64(port + 16) != read64(canonical + 16) ||
      read64(port + 48) != read64(canonical + 48) ||
      read64(port + 56) != read64(canonical + 56) ||
      read64(port + 64) != read64(canonical + 64) ||
      read64(port + 72) != read64(canonical + 72) ||
      read64(port + 80) != read64(canonical + 80))
    return false;
  // Same-name port aliases duplicate the canonical object's port metadata;
  // explicitly renamed formals keep their own direction and ordinal.
  return read64(port + 40) != read64(canonical + 40) ||
         (read32(port + 4) & kPortIdentityCaps) ==
             (read32(canonical + 4) & kPortIdentityCaps);
}

} // namespace

static bool isVectorSemantic(uint32_t kind) {
  return (kind >= TALOS_RT_DESIGN_SEMANTIC_BYTE &&
          kind <= TALOS_RT_DESIGN_SEMANTIC_TIME) ||
         kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
         kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
}

bool DatabaseValidator::checkRelations() {
  using PortConnectionIdentity =
      std::tuple<uint64_t, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t>;
  auto portConnectionIdentity = [](const uint8_t *record) {
    return PortConnectionIdentity{read64(record + 16), read64(record + 48),
                                  read64(record + 56), read64(record + 64),
                                  read64(record + 72), read64(record + 80)};
  };
  std::optional<std::vector<std::pair<PortConnectionIdentity, uint32_t>>>
      connectionObjects;
  // Nets that an alias joins (IEEE 1800-2023 10.11) have the same physical
  // storage. The one with the name of the port, if any, is its connection.
  auto isConnectionTarget = [&](const uint8_t *port, uint32_t targetIndex) {
    if (!connectionObjects) {
      connectionObjects.emplace();
      connectionObjects->reserve(static_cast<size_t>(database.objectCount));
      for (uint32_t index = 0; index != database.objectCount; ++index) {
        const uint8_t *record =
            database.data + database.objects + uint64_t{index} * kObjectSize;
        uint32_t kind = recordKind(record);
        if (kind == TALOS_RT_DESIGN_RECORD_STORAGE ||
            kind == TALOS_RT_DESIGN_RECORD_NET)
          connectionObjects->emplace_back(portConnectionIdentity(record),
                                          index);
      }
      std::sort(connectionObjects->begin(), connectionObjects->end());
    }
    PortConnectionIdentity identity = portConnectionIdentity(port);
    auto first = std::lower_bound(
        connectionObjects->begin(), connectionObjects->end(), identity,
        [](const auto &entry, const PortConnectionIdentity &key) {
          return entry.first < key;
        });
    auto last =
        std::upper_bound(first, connectionObjects->end(), identity,
                         [](const PortConnectionIdentity &key,
                            const auto &entry) { return key < entry.first; });
    bool found = false;
    for (; first != last; ++first) {
      if (first->second == targetIndex)
        found = true;
      else if (read64(database.data + database.objects +
                      uint64_t{first->second} * kObjectSize + 40) ==
               read64(port + 40))
        return false;
    }
    return found;
  };

  incomingRelations = std::vector<IncomingRelation>(database.statementCount);
  bool havePreviousRelation = false;
  uint8_t previousTable = 0;
  uint32_t previousSource = 0;
  uint16_t previousSelector = 0;
  bool previousIterate = false;
  uint32_t previousOrdinal = 0;
  uint16_t currentSourceKind = 0;
  uint32_t expectedOrdinal = 0;
  uint32_t lastRootAssertion = 0;
  std::vector<bool> compactAssertionOwners, objectAssertionOwners;
  uint64_t ownedAssertionOccurrences = 0, propertyDeclarationLinks = 0;
  const talos::reflection::VPITraversalDescriptor *automaticEdge = nullptr;
  uint64_t automaticChildCursor = 0;
  uint32_t previousStatementScopeChild = UINT32_MAX;
  generatedInstanceProofs = std::vector<uint64_t>(
      hasGeneratedInstanceScopes ? database.scopeCount : 0, UINT64_MAX);
  generatedInstanceArrays =
      std::vector<bool>(hasGeneratedInstanceScopes ? database.objectCount : 0);
  std::unordered_map<uint64_t, uint32_t> typedefOwners;
  std::unordered_set<uint32_t> transientImports;
  auto *currentImports = &transientImports;
  std::unordered_set<uint32_t> foreachIndexLocals;
  std::unordered_map<uint32_t, uint32_t> attributeParents;
  std::vector<bool> ownedClockingIO(clockingIOCount ? database.staticObjectCount
                                                    : 0);
  uint32_t ownedClockingIOCount = 0;
  std::optional<uint32_t> clockingIONameOwner;
  std::unordered_set<std::string_view> clockingIONames;
  std::optional<uint32_t> interfaceClockingNameOwner;
  std::unordered_set<std::string_view> interfaceClockingNames;
  firstStaticSuccessor =
      std::vector<uint32_t>(database.staticObjectCount, UINT32_MAX);
  staticSuccessorCount = std::vector<uint32_t>(database.staticObjectCount, 0);
  reachableStatic = std::vector<bool>(database.staticObjectCount, false);
  // Once an automatic group is present, it must be the exact filtered child
  // chain. An entirely absent group remains valid because VPI deliberately
  // falls back to walking that immutable chain for compatibility.
  auto nextAutomaticChild = [&](uint64_t &cursor) {
    while (cursor != 0) {
      const uint8_t *record;
      uint32_t kind;
      if (!getRecord(database, cursor, record, kind) ||
          kind == TALOS_RT_DESIGN_RECORD_TYPE)
        return uint64_t{0};
      uint64_t current = cursor;
      cursor = nextOffset(record, kind);
      // Static records are physically chained below a scope only to make the
      // pointer-free image reachable. Their generated relations carry the
      // actual lexical owner and declaration order.
      if (kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          (read32(record + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0)
        continue;
      if (talos::reflection::vpiObjectSetContains(automaticEdge->targets,
                                                  recordVPIKind(record)))
        return current;
    }
    return uint64_t{0};
  };
  auto automaticGroupComplete = [&] {
    return !automaticEdge ||
           automaticEdge->automaticRelation !=
               talos::reflection::VPIAutomaticRelation::DirectChild ||
           nextAutomaticChild(automaticChildCursor) == 0;
  };
  for (uint64_t index = 0; index != database.relationCount; ++index) {
    const uint8_t *bytes =
        database.data + database.relations + index * kRelationSize;
    talos::reflection::RelationView relation(bytes);
    uint32_t sourceIndex = relation.getSourceIndex();
    uint32_t packedTarget = relation.getTargetIndexAndTable();
    auto targetTable = talos::reflection::unpackTableIndexKind(packedTarget);
    uint32_t targetIndex = talos::reflection::unpackTableIndex(packedTarget);
    uint32_t ordinal = relation.getOrdinal();
    uint16_t selector = relation.getSelector();
    uint16_t packedSource = relation.getSourceKindAndTable();
    auto sourceTable =
        talos::reflection::unpackRelationSourceTable(packedSource);
    bool iterate = talos::reflection::relationSourceIsIterate(packedSource);
    if (!talos::reflection::isValidTableKind(sourceTable) ||
        !talos::reflection::isValidTableKind(targetTable))
      return false;
    uint8_t table = static_cast<uint8_t>(sourceTable);
    uint16_t sourceKind =
        talos::reflection::unpackRelationSourceKind(packedSource);
    if (havePreviousRelation &&
        std::tie(table, sourceIndex, selector, iterate, ordinal) <=
            std::tie(previousTable, previousSource, previousSelector,
                     previousIterate, previousOrdinal))
      return false;
    bool sameSource = havePreviousRelation && table == previousTable &&
                      sourceIndex == previousSource;
    bool sameGroup = sameSource && selector == previousSelector &&
                     iterate == previousIterate;
    if (sameSource) {
      if (sourceKind != currentSourceKind)
        return false;
    } else {
      currentSourceKind = sourceKind;
    }
    if (!sameGroup)
      expectedOrdinal = 0;
    havePreviousRelation = true;
    previousTable = table;
    previousSource = sourceIndex;
    previousSelector = selector;
    previousIterate = iterate;
    previousOrdinal = ordinal;

    const uint8_t *sourceRecord = nullptr;
    const auto *sourceDescriptor =
        talos::reflection::findVPIObjectKind(sourceKind);
    bool rootSource = sourceKind == 0;
    if (!rootSource &&
        (!sourceDescriptor ||
         sourceDescriptor->role != talos::reflection::VPIObjectRole::Concrete))
      return false;
    switch (sourceTable) {
    case talos::reflection::TableKind::Scope:
      if (sourceIndex >= database.scopeCount ||
          (!rootSource &&
           (sourceDescriptor->families &
            talos::reflection::vpiFamilyMask(
                talos::reflection::VPIObjectFamily::Scope)) == 0))
        return false;
      sourceRecord =
          database.data + database.scopes + uint64_t{sourceIndex} * kScopeSize;
      if (rootSource && sourceRecord != database.data + database.root)
        return false;
      break;
    case talos::reflection::TableKind::Object: {
      if (rootSource || sourceIndex >= database.objectCount)
        return false;
      sourceRecord = database.data + database.objects +
                     uint64_t{sourceIndex} * kObjectSize;
      break;
    }
    case talos::reflection::TableKind::Statement:
      if (rootSource || sourceIndex >= database.statementCount)
        return false;
      sourceRecord = database.data + database.statements +
                     uint64_t{sourceIndex} * kStatementSize;
      if (read16(sourceRecord + 36) != sourceKind)
        return false;
      break;
    case talos::reflection::TableKind::StaticObject:
      if (rootSource || sourceIndex >= database.staticObjectCount)
        return false;
      sourceRecord = database.data + database.staticObjects +
                     uint64_t{sourceIndex} * kStaticObjectSize;
      if (read16(sourceRecord + 28) != sourceKind)
        return false;
      break;
    }
    if (sourceTable != talos::reflection::TableKind::Statement &&
        sourceTable != talos::reflection::TableKind::StaticObject) {
      uint32_t intrinsicKind = recordVPIKind(sourceRecord);
      if (intrinsicKind != sourceKind)
        return false;
    }

    const uint8_t *target = nullptr;
    uint32_t targetKind = 0;
    switch (targetTable) {
    case talos::reflection::TableKind::Scope:
      if (targetIndex >= database.scopeCount)
        return false;
      target =
          database.data + database.scopes + uint64_t{targetIndex} * kScopeSize;
      targetKind = recordVPIKind(target);
      break;
    case talos::reflection::TableKind::Object:
      if (targetIndex >= database.objectCount)
        return false;
      target = database.data + database.objects +
               uint64_t{targetIndex} * kObjectSize;
      targetKind = recordVPIKind(target);
      break;
    case talos::reflection::TableKind::Statement:
      if (targetIndex >= database.statementCount)
        return false;
      target = database.data + database.statements +
               uint64_t{targetIndex} * kStatementSize;
      targetKind = read16(target + 36);
      break;
    case talos::reflection::TableKind::StaticObject:
      if (targetIndex >= database.staticObjectCount)
        return false;
      target = database.data + database.staticObjects +
               uint64_t{targetIndex} * kStaticObjectSize;
      targetKind = read16(target + 28);
      break;
    }
    auto mode = iterate ? talos::reflection::VPITraversalMode::Iterate
                        : talos::reflection::VPITraversalMode::Handle;
    const auto *edge =
        talos::reflection::findVPITraversal(sourceKind, selector, mode);
    if (!edge ||
        !talos::reflection::vpiObjectSetContains(edge->targets, targetKind) ||
        ordinal != expectedOrdinal || (!iterate && ordinal != 0))
      return false;
    ++expectedOrdinal;
    if (selector == uint32_t(talos::reflection::VPIRelationKind::ImportRel)) {
      if (sourceTable == talos::reflection::TableKind::Statement &&
          !(read16(sourceRecord + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE))
        return false;
      if (ordinal == 0) {
        transientImports.clear();
        currentImports = &transientImports;
        if (sourceKind == uint32_t(talos::reflection::VPIObjectKind::Package)) {
          uint32_t source = relationEndpoint(sourceTable, sourceIndex);
          if (!compilationUnits.count(source))
            currentImports = &namedPackageImports[source];
        }
      }
      if (!currentImports->insert(packedTarget).second)
        return false;
      if (targetKind == uint32_t(talos::reflection::VPIObjectKind::EnumConst))
        importedEnumConstants.insert(packedTarget);
      else
        importTargets.insert(packedTarget);
    }
    {
      using namespace talos::reflection;
      using Kind = VPIObjectKind;
      using Rel = VPIRelationKind;
      if (selector == uint32_t(Rel::InstanceRel) &&
          vpiObjectSetContains(VPIObjectSetID::TaskFunctionDeclObjects,
                               sourceKind))
        return false; // Derived from the subroutine's lexical scope.
      if (selector == uint32_t(Rel::NetTypedefRel)) {
        if (targetTable != TableKind::Object ||
            recordKind(target) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
            recordedScopeOffset(database, sourceTable, sourceRecord) !=
                recordedScopeOffset(database, targetTable, target))
          return false;
        if (sourceKind == uint32_t(Kind::Package)) {
          auto &owner = packageNettypeOwners[packedTarget];
          if (owner.inventory != UINT32_MAX)
            return false;
          owner.inventory = relationEndpoint(sourceTable, sourceIndex);
        }
      }
      if (targetKind == uint32_t(Kind::SpecParam) &&
          selector == uint32_t(Kind::SpecParam)) {
        auto found = specparams.find(targetIndex);
        if (sourceTable != TableKind::Scope ||
            targetTable != TableKind::StaticObject ||
            sourceIndex != read32(target + 8) || found == specparams.end() ||
            (found->second & 1))
          return false;
        found->second |= 1;
      }
      if (sourceKind == uint32_t(Kind::SpecParam) &&
          selector == uint32_t(Rel::InstanceRel)) {
        auto found = specparams.find(sourceIndex);
        if (sourceTable != TableKind::StaticObject ||
            targetTable != TableKind::Scope ||
            targetIndex != read32(sourceRecord + 8) ||
            found == specparams.end() || (found->second & 2))
          return false;
        found->second |= 2;
      }
      if (selector == uint32_t(Rel::DelayRel) &&
          isVPIPrimitiveDelayOwner(sourceKind)) {
        if (!isVPIConstantDeclaration(targetKind))
          return false;
        primitiveDelayArities.try_emplace(
            relationEndpoint(sourceTable, sourceIndex), 1);
      }
      if (targetKind == uint32_t(Kind::Tchk) &&
          selector == uint32_t(Kind::Tchk)) {
        auto check = timingChecks.find(targetIndex);
        if (targetTable != TableKind::StaticObject ||
            check == timingChecks.end())
          return false;
        if (iterate) {
          if (sourceTable != TableKind::Scope ||
              sourceIndex != read32(target + 8) || check->second.inventory)
            return false;
          check->second.inventory = true;
        } else {
          auto term = timingTerms.find(sourceIndex);
          if (sourceTable != TableKind::StaticObject ||
              term == timingTerms.end() || term->second.reverse != UINT32_MAX ||
              read32(sourceRecord + 8) != read32(target + 8))
            return false;
          term->second.reverse = targetIndex;
        }
      }
      if (sourceKind == uint32_t(Kind::Tchk)) {
        auto check = timingChecks.find(sourceIndex);
        if (sourceTable != TableKind::StaticObject ||
            check == timingChecks.end())
          return false;
        uint16_t flags = read16(sourceRecord + 30);
        auto *layout = vpiTimingCheckLayout(flags & timingCheckTypeMask);
        if (selector == uint32_t(Kind::Module)) {
          if (targetTable != TableKind::Scope ||
              targetIndex != read32(sourceRecord + 8) || check->second.module)
            return false;
          check->second.module = true;
        } else if (selector == uint32_t(Rel::TchkRefTermRel) ||
                   selector == uint32_t(Rel::TchkDataTermRel)) {
          auto term = timingTerms.find(targetIndex);
          auto &role = selector == uint32_t(Rel::TchkRefTermRel)
                           ? check->second.reference
                           : check->second.data;
          if (targetTable != TableKind::StaticObject ||
              term == timingTerms.end() || term->second.check != UINT32_MAX ||
              role != UINT32_MAX ||
              read32(sourceRecord + 8) != read32(target + 8))
            return false;
          role = targetIndex;
          term->second.check = sourceIndex;
        } else if (selector == uint32_t(Rel::TchkNotifierRel)) {
          // With a complete argument list the notifier aliases its argument.
          if (!(flags & timingCheckArgumentsUnavailable))
            return false;
        } else if (selector == uint32_t(Rel::ExprRel)) {
          if ((flags & timingCheckArgumentsUnavailable) ||
              targetKind == uint32_t(Kind::TchkTerm) ||
              ordinal >= layout->arguments - layout->firstLimit -
                             vpiTimingCheckLimitCount(flags) ||
              ((flags & timingCheckHasNotifier) &&
               ordinal == vpiTimingCheckNotifierOrdinal(flags) &&
               !vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                                     targetKind)))
            return false;
        } else if (selector == uint32_t(Rel::DelayRel) &&
                   (vpiTimingCheckLimitCount(flags) != 1 ||
                    !isVPIConstantDeclaration(targetKind))) {
          return false;
        }
      }
      if (targetKind == uint32_t(Kind::TchkTerm) &&
          selector == uint32_t(Kind::TchkTerm)) {
        auto term = timingTerms.find(targetIndex);
        if (targetTable != TableKind::StaticObject ||
            term == timingTerms.end() || term->second.signal)
          return false;
        term->second.signal = sourceRecord - database.data;
      }
      if (sourceKind == uint32_t(Kind::TchkTerm) &&
          selector == uint32_t(Rel::ExprRel) &&
          (vpiObjectSetContains(VPIObjectSetID::NetObjects, targetKind) ||
           vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                                targetKind)))
        specifyTermSignals.try_emplace(sourceIndex, target - database.data);
      if (targetKind == uint32_t(Kind::ModPath) &&
          selector == uint32_t(Kind::ModPath)) {
        auto path = modulePaths.find(targetIndex);
        if (targetTable != TableKind::StaticObject || path == modulePaths.end())
          return false;
        if (iterate) {
          if (sourceTable != TableKind::Scope ||
              sourceIndex != read32(target + 8) || path->second.inventory)
            return false;
          path->second.inventory = true;
        } else {
          auto term = pathTerms.find(sourceIndex);
          if (sourceTable != TableKind::StaticObject ||
              term == pathTerms.end() ||
              read32(sourceRecord + 8) != read32(target + 8) ||
              term->second.reverse != UINT32_MAX)
            return false;
          term->second.reverse = targetIndex;
        }
      }
      if (sourceKind == uint32_t(Kind::ModPath)) {
        auto path = modulePaths.find(sourceIndex);
        if (sourceTable != TableKind::StaticObject || path == modulePaths.end())
          return false;
        if (selector == uint32_t(Rel::InstanceRel) ||
            selector == uint32_t(Kind::Module)) {
          if (targetTable != TableKind::Scope ||
              targetIndex != read32(sourceRecord + 8))
            return false;
          if (selector == uint32_t(Rel::InstanceRel))
            path->second.instance = true;
          else
            path->second.module = true;
        } else if (selector == uint32_t(Rel::ModPathInRel) ||
                   selector == uint32_t(Rel::ModPathOutRel) ||
                   selector == uint32_t(Rel::ModDataPathInRel)) {
          bool input = selector == uint32_t(Rel::ModPathInRel);
          bool output = selector == uint32_t(Rel::ModPathOutRel);
          auto term = pathTerms.find(targetIndex);
          if (targetTable != TableKind::StaticObject ||
              term == pathTerms.end() || term->second.owner != UINT32_MAX ||
              read32(sourceRecord + 8) != read32(target + 8) ||
              pathTermProperty(20, read16(target + 30)) != (output ? 2u : 1u) ||
              (!input && pathTermProperty(36, read16(target + 30))))
            return false;
          term->second.owner = sourceIndex;
          if (input) {
            uint32_t edge = pathTermProperty(36, read16(target + 30));
            if (path->second.inputs && path->second.edge != edge)
              return false;
            path->second.edge = edge;
            ++path->second.inputs;
          } else if (output)
            ++path->second.outputs;
          else
            ++path->second.data;
        } else if (selector == uint32_t(Rel::DelayRel)) {
          if (!isVPIConstantDeclaration(targetKind))
            return false;
          if (targetKind == uint32_t(Kind::SpecParam)) {
            uint32_t semantic = 0;
            if (targetTable != TableKind::StaticObject ||
                read32(target + 8) != read32(sourceRecord + 8) ||
                !findSemanticRootBinding(database, packedTarget, semantic) ||
                (read32(database.data + database.semanticTypes +
                        uint64_t{semantic} * kSemanticTypeSize) &
                 0xff) == TALOS_RT_DESIGN_SEMANTIC_STRING)
              return false;
          }
        } else if (selector == uint32_t(Rel::ConditionRel) &&
                   modulePathProperty(71, read16(sourceRecord + 30))) {
          return false;
        }
      }
      if (targetKind == uint32_t(Kind::PathTerm) &&
          selector == uint32_t(Kind::PathTerm)) {
        auto term = pathTerms.find(targetIndex);
        if (targetTable != TableKind::StaticObject || term == pathTerms.end() ||
            term->second.net ||
            !vpiObjectSetContains(VPIObjectSetID::NetObjects, sourceKind))
          return false;
        term->second.net = sourceRecord - database.data;
      }
      if (sourceKind == uint32_t(Kind::PathTerm) &&
          selector == uint32_t(Rel::ExprRel) &&
          vpiObjectSetContains(VPIObjectSetID::NetObjects, targetKind))
        specifyTermSignals.try_emplace(sourceIndex, target - database.data);
    }
    const bool assertionInventory =
        iterate &&
        selector == uint32_t(talos::reflection::VPIRelationKind::AssertionRel);
    if (assertionInventory && rootSource) {
      if (ordinal != 0 && packedTarget <= lastRootAssertion)
        return false;
      lastRootAssertion = packedTarget;
    }
    if (rootSource && iterate &&
        selector == uint32_t(talos::reflection::VPIRelationKind::InstanceRel)) {
      auto unit = compilationUnits.find(packedTarget);
      if (unit != compilationUnits.end()) {
        if (unit->second)
          return false;
        unit->second = true;
      }
    }
    // Canonical builtin identity must not name a typedef declaration, whose
    // independent source identity is encoded by its intrinsic inventory edge.
    if (iterate &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::TypedefRel)) {
      const uint64_t targetOffset =
          static_cast<uint64_t>(target - database.data);
      uint32_t packedOwner = 0;
      if (!talos::reflection::tryPackTableIndex(sourceTable, sourceIndex,
                                                packedOwner))
        return false;
      auto [owner, inserted] = typedefOwners.emplace(targetOffset, packedOwner);
      if (!inserted && owner->second != packedOwner)
        multipleTypedefOwners.insert(targetOffset);
      if (sourceTable == talos::reflection::TableKind::Statement) {
        if (!(read16(sourceRecord + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE) ||
            read32(sourceRecord + 8) == UINT32_MAX ||
            targetTable != talos::reflection::TableKind::Object ||
            recordKind(target) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
            !(read32(target + 4) & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) ||
            read64(target + 16) !=
                database.scopes +
                    uint64_t{read32(sourceRecord + 12)} * kScopeSize)
          return false;
        statementTypedefObjects.insert(
            static_cast<uint64_t>(target - database.data));
      }
      uint32_t packedTarget = 0;
      if (talos::reflection::tryPackTableIndex(targetTable, targetIndex,
                                               packedTarget) &&
          canonicalBuiltinObjects.count(packedTarget))
        return false;
    }
    uint32_t sourceReference = 0;
    if (!talos::reflection::tryPackTableIndex(sourceTable, sourceIndex,
                                              sourceReference))
      return false;
    if (!iterate &&
        sourceKind == uint32_t(talos::reflection::VPIObjectKind::EnumTypespec) &&
        targetKind == uint32_t(talos::reflection::VPIObjectKind::EnumTypespec) &&
        selector == uint32_t(talos::reflection::VPIRelationKind::TypedefAliasRel))
      enumAliasTargets.emplace(sourceReference, packedTarget);
    if (!iterate &&
        sourceKind == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::EnumConst) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIObjectKind::EnumTypespec) &&
        frozenEnumConstants.count(sourceReference)) {
      uint32_t sourceRoot = 0, targetRoot = 0;
      if (!findSemanticRootBinding(database, sourceReference, sourceRoot) ||
          !findSemanticRootBinding(database, packedTarget, targetRoot) ||
          sourceRoot != targetRoot ||
          !frozenEnumOwners.emplace(sourceReference, packedTarget).second)
        return false;
    }
    if (iterate &&
        sourceKind == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::EnumTypespec) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIObjectKind::EnumConst) &&
        frozenEnumConstants.count(packedTarget)) {
      auto &inventory = frozenEnumInventories[sourceReference];
      if (ordinal != inventory.size())
        return false;
      inventory.push_back(packedTarget);
    }
    if (targetTable == talos::reflection::TableKind::StaticObject) {
      if (sourceTable == talos::reflection::TableKind::StaticObject) {
        if (firstStaticSuccessor[sourceIndex] == UINT32_MAX)
          firstStaticSuccessor[sourceIndex] =
              static_cast<uint32_t>(staticSuccessors.size());
        ++staticSuccessorCount[sourceIndex];
        staticSuccessors.push_back(targetIndex);
      } else {
        reachableStatic[targetIndex] = true;
      }
    }

    auto relationBacked = [](const uint8_t *record) {
      uint32_t kind = recordKind(record);
      return kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
             (read32(record + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0;
    };
    bool relationBackedTarget =
        targetTable == talos::reflection::TableKind::StaticObject ||
        (targetTable == talos::reflection::TableKind::Object &&
         relationBacked(target));
    bool classParameterInventory =
        iterate &&
        sourceKind == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::ClassTypespec) &&
        selector ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::Parameter);
    bool lexicalParameterReference =
        classParameterInventory &&
        sourceTable == talos::reflection::TableKind::Object &&
        (read32(sourceRecord + 4) &
         TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC) != 0;
    bool lexicalForward =
        !lexicalParameterReference && !assertionInventory &&
        (selector == targetKind || classParameterInventory ||
         edge->automaticRelation ==
             talos::reflection::VPIAutomaticRelation::DirectChild);
    // Relation-backed lexical containment is independent of the physical
    // record chain. Pair each real declaration edge with the generated
    // reverse vpiScope relation so malformed images cannot disagree by query
    // direction. Semantic cross-references such as vpiDerivedClasses are not
    // declaration edges even though they also target a class definition.
    if (iterate && !rootSource && relationBackedTarget && lexicalForward) {
      auto [first, last] = traversalRange(targetKind);
      bool hasMatchingParent = std::any_of(
          first, last,
          [&](const talos::reflection::VPITraversalDescriptor &parentEdge) {
            return parentEdge.mode ==
                       talos::reflection::VPITraversalMode::Handle &&
                   parentEdge.automaticRelation ==
                       talos::reflection::VPIAutomaticRelation::ParentScope &&
                   talos::reflection::vpiObjectSetContains(parentEdge.targets,
                                                           sourceKind);
          });
      if (hasMatchingParent)
        staticLexicalChildren.insert(lexicalPair(
            relationEndpoint(sourceTable, sourceIndex), packedTarget));
    }

    uint32_t sourceEndpoint = relationEndpoint(sourceTable, sourceIndex);
    if (!lexicalCallScopes.empty() && iterate && !rootSource &&
        selector == targetKind &&
        (targetKind ==
             uint32_t(talos::reflection::VPIObjectKind::SequenceDecl) ||
         targetKind ==
             uint32_t(talos::reflection::VPIObjectKind::PropertyDecl))) {
      auto [entry, inserted] = assertionDeclarationScopes.try_emplace(
          target - database.data, sourceEndpoint);
      if (!inserted && entry->second != sourceEndpoint)
        return false;
    }
    if (!iterate &&
        selector == uint32_t(talos::reflection::VPIRelationKind::ReturnRel)) {
      if (sourceTable != talos::reflection::TableKind::Object ||
          recordKind(sourceRecord) != TALOS_RT_DESIGN_RECORD_FUNCTION ||
          (read32(sourceRecord + 4) & TALOS_RT_DESIGN_CAP_INTERNAL) ||
          voidFunctions.count(sourceEndpoint) ||
          (!frameLocals.count(packedTarget) &&
           !lexicalVariableStorage.count(packedTarget)) ||
          fixedNames.find(sourceEndpoint) == fixedNames.end() ||
          fixedNames.find(packedTarget) == fixedNames.end() ||
          fixedNames.at(sourceEndpoint) != fixedNames.at(packedTarget) ||
          !functionReturns.emplace(packedTarget, sourceEndpoint).second)
        return false;
    }
    if (unresolvedTypeAliases.count(packedTarget)) {
      if (iterate &&
          selector == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::Parameter))
        return false;
      if (iterate &&
          selector == static_cast<uint32_t>(
                          talos::reflection::VPIRelationKind::TypedefRel)) {
        if (sourceKind != static_cast<uint32_t>(
                              talos::reflection::VPIObjectKind::ClassDefn) ||
            !unresolvedAliasOwners.emplace(packedTarget, sourceEndpoint).second)
          return false;
      }
    }
    if (unresolvedTypeAliases.count(sourceEndpoint)) {
      if (iterate)
        return false;
      if (selector ==
          static_cast<uint32_t>(
              talos::reflection::VPIRelationKind::TypedefAliasRel)) {
        if ((!unresolvedTypeAliases.count(packedTarget) &&
             !unresolvedTypeParameters.count(packedTarget)) ||
            !unresolvedAliasTargets.emplace(sourceEndpoint, packedTarget)
                 .second)
          return false;
      } else if (selector ==
                 static_cast<uint32_t>(
                     talos::reflection::VPIRelationKind::ScopeRel)) {
        uint64_t ownerScope =
            targetTable == talos::reflection::TableKind::StaticObject
                ? database.scopes + uint64_t{read32(target + 8)} * kScopeSize
                : read64(target + 16);
        if (targetKind != static_cast<uint32_t>(
                              talos::reflection::VPIObjectKind::ClassDefn) ||
            read64(sourceRecord + 16) != ownerScope ||
            !unresolvedAliasScopes.emplace(sourceEndpoint, packedTarget).second)
          return false;
      } else {
        return false;
      }
    }

    const bool foreachOwner =
        sourceTable == talos::reflection::TableKind::Statement &&
        sourceKind == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::ForeachStmt);
    const bool variablesIteration =
        iterate &&
        selector == uint32_t(talos::reflection::VPIRelationKind::VariablesRel);
    // IEEE 1800-2023 37.75 defines vpiVariables on a foreach as a reference
    // to the indexed variable. Its declaration keeps its own lexical owner.
    const bool foreachCollection = foreachOwner && variablesIteration;
    const bool variableInventory = !foreachOwner && variablesIteration;
    if (iterate && (lexicalForward || variableInventory) &&
        sourceClassProperties.count(packedTarget)) {
      if (sourceKind !=
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::ClassDefn))
        return false;
      auto [entry, inserted] =
          sourceClassPropertyOwners.emplace(packedTarget, sourceEndpoint);
      if (!inserted && entry->second != sourceEndpoint)
        return false;
    }
    const bool generatedMemory =
        sourceKind == uint32_t(talos::reflection::VPIObjectKind::GenScope) &&
        selector == uint32_t(talos::reflection::VPIObjectKind::Memory);
    if (generatedMemory && !lexicalVariableStorage.count(packedTarget))
      return false;
    if (iterate && (lexicalForward || generatedMemory || variableInventory) &&
        lexicalVariableStorage.count(packedTarget)) {
      auto [owner, inserted] =
          lexicalVariableOwners.emplace(packedTarget, sourceEndpoint);
      if (!inserted && owner->second != sourceEndpoint)
        return false;
    }
    if (!iterate && lexicalVariableStorage.count(sourceEndpoint) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::ScopeRel)) {
      uint64_t physicalScope = 0;
      // The declaration of a class method is not its executable code unit: that
      // one belongs to the specialization.
      const bool declaredSubroutine =
          targetKind == uint32_t(talos::reflection::VPIObjectKind::Task) ||
          targetKind == uint32_t(talos::reflection::VPIObjectKind::Function);
      if (targetTable == talos::reflection::TableKind::Statement) {
        if (!(read16(target + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE) ||
            read32(target + 8) >= database.objectCount)
          return false;
        const uint8_t *unit = database.data + database.objects +
                              uint64_t{read32(target + 8)} * kObjectSize;
        if ((recordKind(unit) != TALOS_RT_DESIGN_RECORD_PROCESS &&
             recordKind(unit) != TALOS_RT_DESIGN_RECORD_FUNCTION) ||
            (read32(unit + 4) & TALOS_RT_DESIGN_CAP_INTERNAL))
          return false;
        physicalScope =
            database.scopes + uint64_t{read32(target + 12)} * kScopeSize;
      } else if (targetKind ==
                     uint32_t(talos::reflection::VPIObjectKind::Package) ||
                 targetKind ==
                     uint32_t(talos::reflection::VPIObjectKind::GenScope) ||
                 (declaredSubroutine &&
                  (targetTable == talos::reflection::TableKind::StaticObject ||
                   recordKind(target) ==
                       TALOS_RT_DESIGN_RECORD_STATIC_OBJECT))) {
        if (targetTable == talos::reflection::TableKind::StaticObject)
          physicalScope =
              database.scopes + uint64_t{read32(target + 8)} * kScopeSize;
        else if (targetTable == talos::reflection::TableKind::Object &&
                 recordKind(target) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
          physicalScope = read64(target + 16);
        else
          return false;
      } else if (targetTable == talos::reflection::TableKind::Object &&
                 (recordKind(target) == TALOS_RT_DESIGN_RECORD_PROCESS ||
                  recordKind(target) == TALOS_RT_DESIGN_RECORD_FUNCTION) &&
                 (targetKind == static_cast<uint32_t>(
                                    talos::reflection::VPIObjectKind::Task) ||
                  targetKind ==
                      static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::Function))) {
        physicalScope = read64(target + 16);
      } else {
        return false;
      }
      auto name = fixedNames.find(sourceEndpoint);
      if ((targetTable == talos::reflection::TableKind::Object &&
           (read32(target + 4) & TALOS_RT_DESIGN_CAP_INTERNAL)) ||
          read64(sourceRecord + 16) != physicalScope ||
          name == fixedNames.end() || name->second.empty() ||
          !localNames[packedTarget].insert(name->second).second ||
          !lexicalVariableScopes.emplace(sourceEndpoint, packedTarget).second)
        return false;
    }
    const bool foreachIndex =
        foreachOwner && iterate &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::LoopVarsRel);
    if (foreachNulls.count(sourceEndpoint))
      return false;
    if (foreachNulls.count(packedTarget)) {
      if (!foreachIndex || read32(target + 8) != read32(sourceRecord + 12) ||
          !foreachNullOwners.emplace(packedTarget, sourceEndpoint).second)
        return false;
    }
    if (foreachCollection) {
      if (ordinal ||
          !foreachCollections.emplace(sourceEndpoint, packedTarget).second)
        return false;
    }
    if (foreachIndex) {
      ++foreachSlotCounts[sourceEndpoint];
      if (!foreachNulls.count(packedTarget) &&
          (!frameLocals.count(packedTarget) ||
           targetKind != static_cast<uint32_t>(
                             talos::reflection::VPIObjectKind::IntVar) ||
           !foreachIndexLocals.insert(packedTarget).second))
        return false;
    }
    if (iterate && (lexicalForward || foreachIndex || variableInventory) &&
        frameLocals.count(packedTarget)) {
      if (frameLocalOwners.at(packedTarget) != sourceEndpoint)
        return false;
      frameLocalForward.insert(packedTarget);
    }
    if (!iterate && frameLocals.count(sourceEndpoint) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::ScopeRel)) {
      if (frameLocalOwners.at(sourceEndpoint) != packedTarget)
        return false;
      frameLocalReverse.insert(sourceEndpoint);
    }
    if (!iterate && sourceClassProperties.count(sourceEndpoint) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::ScopeRel)) {
      if (targetKind !=
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::ClassDefn))
        return false;
      sourceClassPropertyScopes.emplace(sourceEndpoint, packedTarget);
    }
    if (!iterate &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::ScopeRel)) {
      auto callOwner = callOwners.find(sourceEndpoint);
      if (callOwner != callOwners.end()) {
        const uint8_t *owner = database.data + database.objects +
                               uint64_t{callOwner->second} * kObjectSize;
        uint32_t initializer = 0;
        if (sourceTable == talos::reflection::TableKind::Statement &&
            (read16(sourceRecord + 38) &
             talos::reflection::statementGeneratedScope)) {
          talos::reflection::TableKind scopeTable;
          uint32_t scopeIndex = 0;
          if (!effectiveStatementScope(database, sourceIndex, scopeTable,
                                       scopeIndex) ||
              scopeTable != targetTable || scopeIndex != targetIndex)
            return false;
        } else if (findInitializerSource(database, read64(owner + 8),
                                         initializer)) {
          if (initializerSourceScope(database, initializer) != packedTarget)
            return false;
        } else
          switch (targetTable) {
          case talos::reflection::TableKind::Statement:
            if (read32(target + 8) != callOwner->second ||
                !(read16(target + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE))
              return false;
            break;
          case talos::reflection::TableKind::Object:
          case talos::reflection::TableKind::StaticObject: {
            uint32_t source = 0;
            uint64_t sourceOffset = 0;
            if (generatedProcessScope(database, owner, packedTarget,
                                      read64(owner + 16)))
              break;
            if (!findCallableSource(database, callOwner->second, source,
                                    sourceOffset) ||
                source != packedTarget)
              return false;
            break;
          }
          case talos::reflection::TableKind::Scope: {
            const auto *ownerKind =
                talos::reflection::findVPIObjectKind(recordVPIKind(owner));
            uint32_t source = 0;
            uint64_t sourceOffset = 0;
            if (findCallableSource(database, callOwner->second, source,
                                   sourceOffset) ||
                read64(owner + 16) != uint64_t(target - database.data) ||
                (ownerKind && (ownerKind->families &
                               talos::reflection::vpiFamilyMask(
                                   talos::reflection::VPIObjectFamily::Scope))))
              return false;
            break;
          }
          }
        callScopes.insert(sourceEndpoint);
      }
    }
    if (!iterate &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::ExprRel) &&
        unavailableParameterDefaults.count(sourceEndpoint) != 0)
      return false;
    if (iterate && !lexicalParameterReference &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIObjectKind::Parameter) &&
        targetKind == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::Parameter)) {
      if (!parameterPositions
               .emplace(packedTarget, std::make_pair(sourceEndpoint, ordinal))
               .second)
        return false;
    }
    auto primitiveKind = [](uint32_t kind) {
      using K = talos::reflection::VPIObjectKind;
      return kind == static_cast<uint32_t>(K::Gate) ||
             kind == static_cast<uint32_t>(K::Switch) ||
             kind == static_cast<uint32_t>(K::Udp);
    };
    if (iterate && primitiveKind(sourceKind) &&
        selector ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::PrimTerm)) {
      if (!primitiveTerminals.count(packedTarget) ||
          sourceTable != talos::reflection::TableKind::Object ||
          recordKind(sourceRecord) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          read64(sourceRecord + 16) !=
              (targetTable == talos::reflection::TableKind::StaticObject
                   ? database.scopes + uint64_t{read32(target + 8)} * kScopeSize
                   : read64(target + 16)) ||
          ordinal > INT32_MAX ||
          !terminalOwners.emplace(packedTarget, sourceEndpoint).second)
        return false;
    }
    if (!iterate && primitiveTerminals.count(sourceEndpoint) &&
        selector == static_cast<uint32_t>(
                        talos::reflection::VPIRelationKind::PrimitiveRel)) {
      if (!primitiveKind(targetKind) ||
          targetTable != talos::reflection::TableKind::Object ||
          recordKind(target) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          (sourceTable == talos::reflection::TableKind::StaticObject
               ? database.scopes +
                     uint64_t{read32(sourceRecord + 8)} * kScopeSize
               : read64(sourceRecord + 16)) != read64(target + 16) ||
          !terminalPrimitives.emplace(sourceEndpoint, packedTarget).second)
        return false;
    }
    bool sourceExpression = sourceExpressionObjects.count(sourceEndpoint) != 0;
    bool targetExpression = sourceExpressionObjects.count(packedTarget) != 0;
    using Kind = talos::reflection::VPIObjectKind;
    using Relation = talos::reflection::VPIRelationKind;
    if (selector == uint32_t(Kind::Attribute)) {
      if (targetTable != talos::reflection::TableKind::StaticObject ||
          targetKind != uint32_t(Kind::Attribute) ||
          recordedScopeOffset(database, sourceTable, sourceRecord) !=
              recordedScopeOffset(database, targetTable, target) ||
          !attributeOwners.emplace(packedTarget, sourceEndpoint).second)
        return false;
    }
    if (sourceKind == uint32_t(Kind::Attribute) &&
        selector == uint32_t(Relation::ParentRel) &&
        !attributeParents.emplace(sourceEndpoint, packedTarget).second)
      return false;
    if (sourceKind == uint32_t(Kind::Interface) &&
        selector == uint32_t(Kind::ClockingBlock)) {
      auto name = fixedNames.find(packedTarget);
      if (name != fixedNames.end()) {
        if (interfaceClockingNameOwner != sourceEndpoint) {
          interfaceClockingNames.clear();
          interfaceClockingNameOwner = sourceEndpoint;
        }
        if (name->second.empty() ||
            !interfaceClockingNames.insert(name->second).second ||
            recordedScopeOffset(database, targetTable, target) !=
                uint64_t(sourceRecord - database.data))
          return false;
      }
    }
    if (selector == uint32_t(Kind::ClockingIODecl)) {
      if (!clockingIOCount || sourceKind != uint32_t(Kind::ClockingBlock) ||
          targetTable != talos::reflection::TableKind::StaticObject ||
          recordedScopeOffset(database, sourceTable, sourceRecord) !=
              recordedScopeOffset(database, targetTable, target) ||
          ownedClockingIO[targetIndex])
        return false;
      ownedClockingIO[targetIndex] = true;
      ++ownedClockingIOCount;
      if (clockingIONameOwner != sourceEndpoint) {
        // Relations are grouped by source and selector in the image.
        clockingIONames.clear();
        clockingIONameOwner = sourceEndpoint;
      }
      std::string_view name;
      if (!getRelativeString(read32(target + 16), name) ||
          !clockingIONames.insert(name).second)
        return false;
    }
    if (selector == uint32_t(Relation::GlobalClockingRel)) {
      uint16_t clocking = uint16_t(Kind::ClockingBlock);
      if (sourceTable != talos::reflection::TableKind::Scope ||
          recordedScopeOffset(database, targetTable, target) !=
              uint64_t(sourceRecord - database.data))
        return false;
      uint64_t first = lowerBoundRelation(database, sourceTable, sourceIndex,
                                          clocking, true);
      bool local = false;
      for (; first != database.relationCount; ++first) {
        auto member = relationAt(database, first);
        if (!relationMatches(member, sourceTable, sourceIndex, clocking, true))
          break;
        if (member.getTargetIndexAndTable() == packedTarget) {
          local = true;
          break;
        }
      }
      if (!local)
        return false;
    }
    if (selector == uint32_t(Relation::MatchItemRel))
      return false; // Match items use checked compact expression slots.
    if (sourceKind == uint32_t(Kind::ClockingBlock) &&
        selector == uint32_t(Relation::ClockingEventRel))
      return false; // Clocking blocks own declarative event controls.
    if (talos::reflection::isVPIClockingSkewSlot(sourceKind, selector)) {
      VPIFrozenValue value{};
      uint32_t semantic = 0;
      if (talos::reflection::vpiSkewUsesDelayControl(sourceKind, selector) ||
          sourceTable != talos::reflection::TableKind::StaticObject ||
          !(talos::reflection::decodeAssertionFormalDirection(
                read16(sourceRecord + 30)) &
            2) ||
          !talos::reflection::isVPIConstantDeclaration(targetKind) ||
          !findSemanticRootBinding(database, packedTarget, semantic) ||
          !findFrozenValue(database, packedTarget, value) ||
          !validClockingDelayLiteral(value))
        return false;
    }
    if (sourceKind == uint32_t(Kind::Operation) &&
        targetKind == uint32_t(Kind::NamedEvent) &&
        selector == uint32_t(Relation::OperandRel))
      return false; // Event operations use checked compact expression slots.
    if (sourceKind == uint32_t(Kind::SeqFormalDecl) &&
        selector == uint32_t(Relation::ExprRel) &&
        !sequenceFormalAllowsDefault(database, sourceRecord - database.data))
      return false;
    bool explicitClassAssignment =
        sourceKind == static_cast<uint32_t>(Kind::ParamAssign) &&
        sourceTable == talos::reflection::TableKind::Object &&
        recordKind(sourceRecord) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        (read32(sourceRecord + 4) &
         TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT);
    if (explicitClassAssignment) {
      explicitClassAssignments.insert(sourceEndpoint);
      if (!iterate && selector == static_cast<uint32_t>(Relation::ScopeRel))
        actualScopes.emplace(sourceEndpoint, packedTarget);
    }
    if (!iterate && selector == static_cast<uint32_t>(Relation::ScopeRel) &&
        sourceKind == static_cast<uint32_t>(Kind::ClassTypespec) &&
        sourceTable == talos::reflection::TableKind::Object &&
        (read32(sourceRecord + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC))
      lexicalClassScopes.emplace(sourceEndpoint, packedTarget);
    bool sharedClassDefault =
        !iterate && selector == static_cast<uint32_t>(Relation::RhsRel) &&
        sourceKind == static_cast<uint32_t>(Kind::ParamAssign) &&
        sourceTable == talos::reflection::TableKind::Object &&
        recordKind(sourceRecord) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        (read32(sourceRecord + 4) &
         TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT);
    if (targetExpression && !sharedClassDefault) {
      bool defaultRoot = !iterate &&
                         selector == static_cast<uint32_t>(Relation::ExprRel) &&
                         sourceKind == static_cast<uint32_t>(Kind::Parameter);
      bool operand = iterate &&
                     selector == static_cast<uint32_t>(Relation::OperandRel) &&
                     sourceExpression &&
                     sourceKind == static_cast<uint32_t>(Kind::Operation);
      bool actualRoot = !iterate && explicitClassAssignment &&
                        selector == static_cast<uint32_t>(Relation::RhsRel);
      if ((!defaultRoot && !operand && !actualRoot) ||
          !expressionParents.emplace(packedTarget, sourceEndpoint).second)
        return false;
      uint64_t ownerScope =
          sourceTable == talos::reflection::TableKind::StaticObject
              ? database.scopes +
                    uint64_t{read32(sourceRecord + 8)} * kScopeSize
              : read64(sourceRecord + 16);
      if (read64(target + 16) != ownerScope)
        return false;
    }
    bool parameterLeaf = targetKind == static_cast<uint32_t>(Kind::Parameter);
    if (sourceExpression) {
      if (!iterate || selector != static_cast<uint32_t>(Relation::OperandRel) ||
          sourceKind != static_cast<uint32_t>(Kind::Operation) ||
          (!targetExpression && !parameterLeaf))
        return false;
      ++expressionOperandCounts[sourceEndpoint];
      if (parameterLeaf)
        expressionReferences.emplace_back(sourceEndpoint, packedTarget);
    } else if (!iterate &&
               selector == static_cast<uint32_t>(Relation::ExprRel) &&
               sourceKind == static_cast<uint32_t>(Kind::Parameter) &&
               parameterLeaf) {
      expressionReferences.emplace_back(sourceEndpoint, packedTarget);
    }
    if ((unresolvedTypeParameters.count(sourceEndpoint) != 0 ||
         unresolvedValueParameters.count(sourceEndpoint) != 0) &&
        !iterate) {
      if (selector == static_cast<uint32_t>(
                          talos::reflection::VPIObjectKind::Typespec) &&
          (unresolvedValueParameters.count(sourceEndpoint) != 0 ||
           packedTarget != sourceEndpoint))
        return false;
      if (selector ==
          static_cast<uint32_t>(talos::reflection::VPIRelationKind::ScopeRel)) {
        if (targetKind !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::ClassDefn))
          return false;
        unresolvedParameterParents.emplace(
            sourceEndpoint, lexicalPair(packedTarget, sourceEndpoint));
      }
    }

    uint64_t sourceOffset = static_cast<uint64_t>(sourceRecord - database.data);
    uint64_t targetOffset = static_cast<uint64_t>(target - database.data);
    using Table = talos::reflection::TableKind;
    if (iterate && ordinal == 0 && sourceKind == uint32_t(Kind::PropertyInst) &&
        selector == uint32_t(Relation::ArgumentRel)) {
      auto expected = propertyFormalCount(database, sourceEndpoint);
      uint64_t end = upperBoundRelation(database, index, sourceTable,
                                        sourceIndex, selector, true);
      if (!expected || end - index != *expected)
        return false;
    }
    bool ownsFormal = iterate && targetKind == selector &&
                      ((sourceKind == uint32_t(Kind::PropertyDecl) &&
                        selector == uint32_t(Kind::PropFormalDecl)) ||
                       ((sourceKind == uint32_t(Kind::SequenceDecl) ||
                         sourceKind == uint32_t(Kind::LetDecl)) &&
                        selector == uint32_t(Kind::SeqFormalDecl)));
    bool targetAssertionLocal =
        targetTable == Table::StaticObject &&
        (read16(target + 30) & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL);
    bool ownsAssertionLocal = iterate &&
                              selector == uint32_t(Relation::VariablesRel) &&
                              (sourceKind == uint32_t(Kind::PropertyDecl) ||
                               sourceKind == uint32_t(Kind::SequenceDecl));
    if (iterate && selector == uint32_t(Relation::VariablesRel) &&
        (ownsAssertionLocal != targetAssertionLocal))
      return false;
    bool ownsSpec = !iterate && targetKind == uint32_t(Kind::PropertySpec) &&
                    (selector == uint32_t(Relation::PropertyRel) ||
                     selector == uint32_t(Kind::PropertySpec));
    bool ownsInstance = targetKind == uint32_t(Kind::PropertyInst) &&
                        (selector == uint32_t(Relation::PropertyRel) ||
                         selector == uint32_t(Kind::PropertyExpr) ||
                         selector == uint32_t(Relation::OperandRel) ||
                         selector == uint32_t(Relation::ArgumentRel) ||
                         selector == uint32_t(Relation::ExprRel));
    if (!iterate && sourceKind == uint32_t(Kind::PropertyInst) &&
        selector == uint32_t(Kind::PropertyDecl))
      ++propertyDeclarationLinks;
    if (ownsSpec || ownsInstance || ownsFormal || ownsAssertionLocal) {
      if ((targetTable != Table::StaticObject &&
           targetTable != Table::Object) ||
          recordedScopeOffset(database, sourceTable, sourceRecord) !=
              recordedScopeOffset(database, targetTable, target))
        return false;
      auto &owners = targetTable == Table::StaticObject ? compactAssertionOwners
                                                        : objectAssertionOwners;
      if (owners.empty())
        owners.resize(targetTable == Table::StaticObject
                          ? database.staticObjectCount
                          : database.objectCount);
      if (owners[targetIndex])
        return false;
      owners[targetIndex] = true;
      ++ownedAssertionOccurrences;
      if (!letFormalProofs.empty() && ownsFormal &&
          sourceKind == uint32_t(Kind::LetDecl))
        letFormalOwners.try_emplace(packedTarget,
                                    std::pair{sourceReference, ordinal});
      if ((!assertionLexicalUses.empty() || !lexicalCallScopes.empty()) &&
          (ownsSpec || ownsInstance || ownsAssertionLocal || ownsFormal))
        assertionLexicalParents.emplace(targetOffset, sourceOffset);
    }
    const bool generateInventory =
        iterate && sourceKind == uint32_t(Kind::GenScope);
    const uint64_t generateScope =
        !generateInventory ? 0
        : sourceTable == Table::StaticObject
            ? database.scopes + uint64_t{read32(sourceRecord + 8)} * kScopeSize
            : read64(sourceRecord + 16);
    if (assertionInventory && !rootSource) {
      if (recordedScopeOffset(database, sourceTable, sourceRecord) !=
          recordedScopeOffset(database, targetTable, target))
        return false;
      if (sourceKind == uint32_t(Kind::Package)) {
        auto &owner = packageAssertionOwners[packedTarget].inventory;
        if (owner)
          return false;
        owner = sourceEndpoint;
      }
    }
    if (!iterate && selector == uint32_t(Relation::InstanceRel) &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::AssertionTargetObjects,
            sourceKind)) {
      uint64_t physicalOwner = 0;
      uint32_t instanceKind = 0;
      if (physicalAssertionInstance(database, sourceTable, sourceRecord,
                                    sourceKind, physicalOwner, instanceKind)) {
        if (physicalOwner != targetOffset)
          return false;
      } else {
        if (targetKind == uint32_t(Kind::Package) &&
            recordedScopeOffset(database, sourceTable, sourceRecord) !=
                recordedScopeOffset(database, targetTable, target))
          return false;
        packageAssertionOwners[sourceEndpoint].reverse = packedTarget;
      }
    }
    if (generateInventory && (selector == uint32_t(Kind::Net) ||
                              selector == uint32_t(Kind::NetArray))) {
      if (targetTable != Table::Object ||
          read64(target + 16) != generateScope ||
          (targetKind != uint32_t(Kind::InterconnectArray) &&
           (recordKind(target) != TALOS_RT_DESIGN_RECORD_NET ||
            (read32(target + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) == 0)) ||
          !lexicalNetDeclarations.try_emplace(targetIndex, true).second)
        return false;
    }
    if (iterate && sourceKind == uint32_t(Kind::Package) &&
        (selector == uint32_t(Kind::Net) ||
         selector == uint32_t(Kind::NetArray))) {
      const bool interconnect = targetKind == uint32_t(Kind::InterconnectNet) ||
                                targetKind == uint32_t(Kind::InterconnectArray);
      if (targetTable != Table::Object ||
          (targetKind != uint32_t(Kind::InterconnectArray) &&
           (recordKind(target) != TALOS_RT_DESIGN_RECORD_NET ||
            (read32(target + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) == 0)) ||
          read64(target + 16) != database.root ||
          recordedScopeOffset(database, sourceTable, sourceRecord) !=
              database.root)
        return false;
      auto &owner = packageNetOwners[targetIndex];
      uint8_t selectorBit = selector == uint32_t(Kind::Net) ? 1 : 2;
      if (owner.selectors == 0) {
        if (!lexicalNetDeclarations.try_emplace(targetIndex, true).second)
          return false;
      } else if (!interconnect || owner.inventory != sourceReference ||
                 (owner.selectors & selectorBit)) {
        return false;
      }
      owner.inventory = sourceReference;
      owner.interconnect = interconnect;
      owner.selectors |= selectorBit;
    }
    const bool generatedInstance =
        generateInventory && targetTable == Table::Scope &&
        (selector == targetKind ||
         selector ==
             uint32_t(talos::reflection::VPIRelationKind::InternalScopeRel));
    if (generatedInstance) {
      if (read64(target + 16) != generateScope)
        return false;
      if (read32(target + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) {
        uint64_t owner = uint64_t{sourceEndpoint} << 2;
        uint64_t &proof = generatedInstanceProofs[targetIndex];
        if (proof == UINT64_MAX)
          proof = owner;
        else if ((proof & ~uint64_t{instanceProof}) != owner)
          return false;
        uint8_t edgeBit =
            selector == targetKind ? instanceInventory : internalScope;
        if (proof & edgeBit)
          return false;
        proof |= edgeBit;
      }
    }
    if (generateInventory && targetTable == Table::Object &&
        selector == targetKind &&
        (targetKind == uint32_t(Kind::ModuleArray) ||
         targetKind == uint32_t(Kind::InterfaceArray) ||
         targetKind == uint32_t(Kind::ProgramArray))) {
      if (read64(target + 16) != generateScope)
        return false;
      if (hasGeneratedInstanceScopes) {
        if (generatedInstanceArrays[targetIndex])
          return false;
        generatedInstanceArrays[targetIndex] = true;
      }
    }
    if (iterate &&
        selector == uint32_t(talos::reflection::VPIObjectKind::GenScopeArray)) {
      // IEEE 1800-2023 37.85. Discover the array through its lexical owner,
      // and recover its instance through the same physical scope chain.
      uint64_t scope = sourceOffset;
      if (sourceTable == Table::StaticObject)
        scope =
            database.scopes + uint64_t{read32(sourceRecord + 8)} * kScopeSize;
      else if (sourceTable == Table::Object)
        scope = read64(sourceRecord + 16);
      if (targetTable != Table::Object || read64(target + 16) != scope)
        return false;
    }
    if (!sameGroup) {
      if (!automaticGroupComplete())
        return false;
      automaticEdge = edge;
      previousStatementScopeChild = UINT32_MAX;
      automaticChildCursor =
          edge->automaticRelation ==
                      talos::reflection::VPIAutomaticRelation::DirectChild &&
                  sourceTable == talos::reflection::TableKind::Scope
              ? read64(sourceRecord + 24)
              : 0;
    } else if (automaticEdge != edge) {
      return false;
    }
    if (inverseConnectionKeys.find(
            (uint64_t{relationEndpoint(sourceTable, sourceIndex)} << 16) |
            selector) != inverseConnectionKeys.end())
      return false;
    if (sharedMemberInventories.count(
            (uint64_t{relationEndpoint(sourceTable, sourceIndex)} << 16) |
            selector))
      return false;
    switch (edge->automaticRelation) {
    case talos::reflection::VPIAutomaticRelation::None:
      break;
    case talos::reflection::VPIAutomaticRelation::DirectChild:
      if (targetTable == Table::Statement &&
          selector == uint32_t(Relation::InternalScopeRel)) {
        Table expectedTable;
        uint32_t expectedIndex = 0;
        if (!(read16(target + 38) & TALOS_RT_DESIGN_STATEMENT_SCOPE) ||
            !effectiveStatementScope(database, targetIndex, expectedTable,
                                     expectedIndex) ||
            sourceTable != expectedTable || sourceIndex != expectedIndex ||
            (previousStatementScopeChild != UINT32_MAX &&
             targetIndex <= previousStatementScopeChild))
          return false;
        previousStatementScopeChild = targetIndex;
        break;
      }
      // Assertion inventories include nested scopes and statements. Their
      // physical instance agreement has already been checked above.
      if (assertionInventory)
        break;
      if (sourceTable == talos::reflection::TableKind::Scope &&
          targetTable == talos::reflection::TableKind::Object &&
          ((recordKind(target) == TALOS_RT_DESIGN_RECORD_NET &&
            (read32(target + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0) ||
           targetKind == uint32_t(Kind::InterconnectArray))) {
        if ((targetKind != uint32_t(Kind::InterconnectNet) &&
             targetKind != uint32_t(Kind::InterconnectArray)) ||
            read64(target + 16) != sourceOffset ||
            lexicalNetDeclarations.try_emplace(targetIndex, false)
                .first->second)
          return false;
      }
      if (relationBackedTarget) {
        break;
      }
      if (generatedInstance)
        break;
      if (sourceTable != talos::reflection::TableKind::Scope ||
          targetTable == talos::reflection::TableKind::Statement ||
          read64(target + 16) != sourceOffset ||
          nextAutomaticChild(automaticChildCursor) != targetOffset)
        return false;
      break;
    case talos::reflection::VPIAutomaticRelation::ParentScope:
      if (sourceTable == talos::reflection::TableKind::Scope &&
          selector == uint32_t(Kind::Module)) {
        uint64_t parent = read64(sourceRecord + 16), expected = 0;
        uint32_t expectedKind = 0;
        if (targetTable != talos::reflection::TableKind::Scope ||
            !isScopeOffset(database, parent) ||
            !enclosingInstance(database,
                               (parent - database.scopes) / kScopeSize, true,
                               expected, expectedKind) ||
            targetOffset != expected)
          return false;
      } else if (sourceTable == talos::reflection::TableKind::Statement) {
        talos::reflection::TableKind expectedTable;
        uint32_t expectedIndex = 0;
        if (!effectiveStatementScope(database, sourceIndex, expectedTable,
                                     expectedIndex) ||
            targetTable != expectedTable || targetIndex != expectedIndex)
          return false;
      } else if (sourceTable == talos::reflection::TableKind::Object &&
                 relationBacked(sourceRecord)) {
        // The relation itself is the canonical lexical owner. The physical
        // scope field only keeps this immutable record reachable and may name
        // a different container (for example a package or enclosing class).
        staticLexicalParents.insert(lexicalPair(
            packedTarget, relationEndpoint(sourceTable, sourceIndex)));
        // Canonical methods share their display name with the lexical
        // declaration. The validated specialization owner keeps this
        // executable view reachable without a second name-index entry.
        if ((read32(sourceRecord + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) !=
                0 &&
            (sourceKind == static_cast<uint32_t>(
                               talos::reflection::VPIObjectKind::Task) ||
             sourceKind == static_cast<uint32_t>(
                               talos::reflection::VPIObjectKind::Function)) &&
            canonicalClassRoots.count(packedTarget) != 0)
          canonicalMethodObjects.insert(sourceOffset);
      } else if (sourceTable == talos::reflection::TableKind::StaticObject) {
        staticLexicalParents.insert(lexicalPair(
            packedTarget, relationEndpoint(sourceTable, sourceIndex)));
      } else if (targetTable != talos::reflection::TableKind::Scope ||
                 read64(sourceRecord + 16) != targetOffset) {
        return false;
      }
      break;
    case talos::reflection::VPIAutomaticRelation::DirectPortConnection:
      if (sourceTable != talos::reflection::TableKind::Object ||
          targetTable != talos::reflection::TableKind::Object ||
          !isWholePortConnection(sourceRecord, target) ||
          !isConnectionTarget(sourceRecord, targetIndex))
        return false;
      break;
    case talos::reflection::VPIAutomaticRelation::IndexedContainer:
      // The relation-index member table below is the canonical bidirectional
      // proof that this selected object belongs to the target array.
      if (targetTable != talos::reflection::TableKind::Object ||
          !relationBacked(target))
        return false;
      break;
    case talos::reflection::VPIAutomaticRelation::DefinitionMemberExpr:
      // Standalone declarations have explicit endpoints. Only virtual
      // definition-member cursors reconstruct this relation from a binding.
      if (sourceTable != talos::reflection::TableKind::StaticObject)
        return false;
      break;
    case talos::reflection::VPIAutomaticRelation::DefinitionMember:
    case talos::reflection::VPIAutomaticRelation::DefinitionMemberParent:
    case talos::reflection::VPIAutomaticRelation::
        DefinitionMemberInstanceRelation:
    case talos::reflection::VPIAutomaticRelation::IndexedContainerLookup:
      // These edges are reconstructed from the image and must not also
      // appear in the per-instance general relation table.
      return false;
    case talos::reflection::VPIAutomaticRelation::EnclosingInstance:
      // A declaration in a package or $unit is physically stored under
      // the design root. Only this case needs an explicit reverse relation.
      if (iterate || selector != uint32_t(Relation::InstanceRel) ||
          sourceTable != Table::Object ||
          read64(sourceRecord + 16) != database.root ||
          targetKind != uint32_t(Kind::Package))
        return false;
      if (sourceKind == uint32_t(Kind::NettypeDecl)) {
        if (recordKind(sourceRecord) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
          return false;
        packageNettypeOwners[sourceReference].reverse = packedTarget;
        break;
      }
      if (recordKind(sourceRecord) != TALOS_RT_DESIGN_RECORD_NET &&
          sourceKind != uint32_t(Kind::InterconnectArray))
        return false;
      packageNetOwners[sourceIndex].reverse = packedTarget;
      break;
    }

    if (!edge->statementContainment)
      continue;
    if (targetTable != talos::reflection::TableKind::Statement)
      return false;
    IncomingRelation &incoming = incomingRelations[targetIndex];
    uint8_t modeBit = iterate ? 2 : 1;
    if (incoming.modeMask == 0) {
      incoming.sourceTable = table;
      incoming.sourceIndex = sourceIndex;
      incoming.sourceKind = sourceKind;
      incoming.selector = selector;
      incoming.ordinal = ordinal;
    } else if ((incoming.modeMask & modeBit) != 0 ||
               std::tie(incoming.sourceTable, incoming.sourceIndex,
                        incoming.sourceKind, incoming.selector,
                        incoming.ordinal) != std::tie(table, sourceIndex,
                                                      sourceKind, selector,
                                                      ordinal)) {
      return false;
    }
    incoming.modeMask |= modeBit;
    haveStatementContainment = true;
    uint32_t targetOwner = read32(target + 8);
    uint32_t targetScope = read32(target + 12);
    uint32_t targetParent = read32(target + 16);
    if ((sourceTable == Table::Object || sourceTable == Table::StaticObject) &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcurrentAssertionObjects,
            sourceKind)) {
      // The assertion contains the action in the VPI model. The statement
      // still carries its executable unit and enclosing lexical statement.
      if (targetOwner == UINT32_MAX ||
          recordedScopeOffset(database, sourceTable, sourceRecord) !=
              database.scopes + uint64_t{targetScope} * kScopeSize)
        return false;
      continue;
    }
    switch (sourceTable) {
    case talos::reflection::TableKind::Scope:
      if (targetOwner != UINT32_MAX || targetParent != UINT32_MAX ||
          targetScope != sourceIndex)
        return false;
      break;
    case talos::reflection::TableKind::Object: {
      uint64_t sourceScope = read64(sourceRecord + 16);
      uint32_t sourceScopeIndex =
          static_cast<uint32_t>((sourceScope - database.scopes) / kScopeSize);
      if (targetParent != UINT32_MAX || targetScope != sourceScopeIndex)
        return false;
      if (targetOwner == UINT32_MAX) {
        const auto *sourceDescriptor =
            talos::reflection::findVPIObjectKind(sourceKind);
        if (!sourceDescriptor ||
            (sourceDescriptor->families &
             talos::reflection::vpiFamilyMask(
                 talos::reflection::VPIObjectFamily::Scope)) == 0)
          return false;
      } else if (targetOwner != sourceIndex) {
        return false;
      }
      break;
    }
    case talos::reflection::TableKind::Statement:
      if (targetParent != sourceIndex ||
          targetOwner != read32(sourceRecord + 8) ||
          targetScope != read32(sourceRecord + 12))
        return false;
      break;
    case talos::reflection::TableKind::StaticObject: {
      uint32_t sourceScope = read32(sourceRecord + 8);
      if (sourceScope >= database.scopeCount || targetOwner != UINT32_MAX ||
          targetParent != UINT32_MAX || targetScope != sourceScope)
        return false;
      break;
    }
    }
  }
  if (!automaticGroupComplete() || callScopes.size() != callOwners.size() ||
      ownedClockingIOCount != clockingIOCount ||
      attributeOwners.size() + database.expressionAttributeCount !=
          attributeCount ||
      attributeOwners != attributeParents ||
      ownedAssertionOccurrences != assertionOccurrenceCount ||
      propertyDeclarationLinks != propertyInstanceCount)
    return false;
  return true;
}

bool DatabaseValidator::checkRelationProofs() {
  for (const auto &[index, owner] : packageNetOwners) {
    // Older images can carry only the forward interconnect inventory.
    if (owner.interconnect && owner.reverse == UINT32_MAX)
      continue;
    if (owner.inventory != owner.reverse)
      return false;
    const uint8_t *net = database.data + database.objects + index * kObjectSize;
    if (owner.interconnect) {
      using Kind = talos::reflection::VPIObjectKind;
      uint8_t required =
          recordVPIKind(net) == uint32_t(Kind::InterconnectArray) ? 2 : 1;
      if (owner.selectors != required)
        return false;
    }
    std::string_view name;
    if (!getString(database, read64(net + 40), name))
      return false;
    if (compilationUnits.count(owner.inventory)) {
      using talos::reflection::compilationUnitPrefix;
      if (name.size() <= compilationUnitPrefix.size() ||
          name.substr(0, compilationUnitPrefix.size()) != compilationUnitPrefix)
        return false;
      continue;
    }
    uint64_t parentOffset = 0;
    if (!packedObjectReferenceOffset(database, owner.inventory, parentOffset))
      return false;
    const uint8_t *record = database.data + parentOffset;
    std::string_view parent;
    if (isStaticObjectOffset(database, parentOffset)
            ? !getRelativeString(read32(record + 16), parent)
            : !getString(database, read64(record + 40), parent))
      return false;
    if (parent.size() >= 2 && parent.substr(parent.size() - 2) == "::")
      parent.remove_suffix(2);
    if (parent.empty() || name.size() <= parent.size() + 2 ||
        name.substr(0, parent.size()) != parent ||
        name.substr(parent.size(), 2) != "::")
      return false;
  }
  if (std::any_of(compilationUnits.begin(), compilationUnits.end(),
                  [](const auto &unit) { return !unit.second; }))
    return false;
  // Older images can carry only the forward declaration inventory.
  for (const auto &[declaration, owner] : packageNettypeOwners)
    if (owner.reverse != UINT32_MAX && owner.reverse != owner.inventory)
      return false;
  if (!importTargets.empty() || !importedEnumConstants.empty()) {
    using namespace talos::reflection;
    using Kind = VPIObjectKind;
    using Rel = VPIRelationKind;
    constexpr uint16_t instance = uint16_t(Rel::InstanceRel);
    std::unordered_set<uint32_t> enumPackages;
    for (uint32_t target : importedEnumConstants) {
      auto owner = frozenEnumOwners.find(target);
      if (owner == frozenEnumOwners.end())
        return false;
      auto table = unpackTableIndexKind(owner->second);
      uint32_t index = unpackTableIndex(owner->second);
      uint64_t row =
          lowerBoundRelation(database, table, index, instance, false);
      if (row == database.relationCount)
        return false;
      auto entry = relationAt(database, row);
      if (!relationMatches(entry, table, index, instance, false))
        return false;
      uint32_t package = entry.getTargetIndexAndTable();
      auto imports = namedPackageImports.find(package);
      if (imports != namedPackageImports.end() && imports->second.count(target))
        return false;
      enumPackages.insert(package);
    }
    uint32_t rootIndex = (database.root - database.scopes) / kScopeSize;
    uint64_t rootFirst = lowerBoundRelation(database, TableKind::Scope,
                                            rootIndex, instance, true);
    for (uint64_t row = rootFirst; row != database.relationCount; ++row) {
      auto relation = relationAt(database, row);
      if (!relationMatches(relation, TableKind::Scope, rootIndex, instance,
                           true))
        break;
      uint32_t package = relation.getTargetIndexAndTable();
      uint64_t offset;
      if (compilationUnits.count(package) ||
          !packedObjectReferenceOffset(database, package, offset) ||
          objectReferenceVPIKind(database, offset) != uint32_t(Kind::Package))
        continue;
      enumPackages.erase(package);
      auto imports = namedPackageImports.find(package);
      if (importTargets.empty() && imports == namedPackageImports.end()) {
        if (enumPackages.empty() && namedPackageImports.empty())
          break;
        continue;
      }
      auto table = unpackTableIndexKind(package);
      uint32_t index = unpackTableIndex(package);
      uint64_t first = lowerBoundRelation(database, table, index, 0, false);
      for (uint64_t member = first; member != database.relationCount;
           ++member) {
        auto entry = relationAt(database, member);
        uint16_t source = entry.getSourceKindAndTable();
        if (entry.getSourceIndex() != index ||
            unpackRelationSourceTable(source) != table)
          break;
        if (!relationSourceIsIterate(source))
          continue;
        uint32_t target = entry.getTargetIndexAndTable();
        switch (entry.getSelector()) {
        case uint16_t(Rel::TypedefRel):
        case uint16_t(Rel::TaskFuncRel):
        case uint16_t(Rel::VariablesRel):
        case uint16_t(Rel::NetTypedefRel):
        case uint16_t(Kind::Net):
        case uint16_t(Kind::NetArray):
        case uint16_t(Kind::NamedEvent):
        case uint16_t(Kind::NamedEventArray):
        case uint16_t(Kind::Parameter):
        case uint16_t(Kind::TypeParameter):
        case uint16_t(Kind::ClassDefn):
        case uint16_t(Kind::PropertyDecl):
        case uint16_t(Kind::SequenceDecl):
        case uint16_t(Kind::LetDecl):
          if (imports != namedPackageImports.end() &&
              imports->second.count(target))
            return false;
          importTargets.erase(target);
          break;
        }
      }
      if (imports != namedPackageImports.end())
        namedPackageImports.erase(imports);
      if (importTargets.empty() && enumPackages.empty() &&
          namedPackageImports.empty())
        break;
    }
    if (!importTargets.empty() || !enumPackages.empty() ||
        !namedPackageImports.empty())
      return false;
  }
  if (std::any_of(specparams.begin(), specparams.end(),
                  [](const auto &parameter) { return parameter.second != 3; }))
    return false;
  for (const auto &[index, check] : timingChecks) {
    using namespace talos::reflection;
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{index} * kStaticObjectSize;
    uint16_t flags = read16(object + 30);
    const auto &layout = *vpiTimingCheckLayout(flags & timingCheckTypeMask);
    if (!check.inventory || !check.module || check.reference == UINT32_MAX ||
        (check.data != UINT32_MAX) != (layout.data != noTimingArgument))
      return false;
    const talos_rt_design_cursor_v1 cursor{database.staticObjects +
                                           uint64_t{index} * kStaticObjectSize};
    VPIRelationRange range{};
    if (!(flags & timingCheckArgumentsUnavailable) &&
        designVPIRelationRange(database, cursor,
                               uint32_t(VPIRelationKind::DelayRel), false,
                               &range) != TALOS_RT_OK)
      return false;
    if ((flags & timingCheckHasNotifier) &&
        (designVPIRelationRange(database, cursor,
                                uint32_t(VPIRelationKind::ExprRel), true,
                                &range) != TALOS_RT_OK ||
         range.count <= vpiTimingCheckNotifierOrdinal(flags)))
      return false;
  }
  for (const auto &[index, term] : timingTerms) {
    auto expected = specifyTermSignals.find(index);
    if (term.check == UINT32_MAX || term.check != term.reverse ||
        (expected != specifyTermSignals.end() &&
         term.signal != expected->second))
      return false;
  }
  for (const auto &[index, path] : modulePaths) {
    using namespace talos::reflection;
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{index} * kStaticObjectSize;
    uint32_t scope = read32(object + 8);
    uint16_t flags = read16(object + 30);
    const uint8_t *instance =
        database.data + database.scopes + uint64_t{scope} * kScopeSize;
    if (!path.inventory || !path.instance ||
        path.module !=
            (recordVPIKind(instance) == uint32_t(VPIObjectKind::Module)) ||
        !path.inputs || !path.outputs || path.data > 1 ||
        (modulePathProperty(37, flags) == 2 &&
         (path.inputs != 1 || path.outputs != 1)) ||
        ((path.data || path.edge) && modulePathProperty(71, flags)) ||
        (!path.data && modulePathProperty(35, flags) != 3))
      return false;
  }
  for (const auto &[index, term] : pathTerms) {
    auto expected = specifyTermSignals.find(index);
    if (term.owner == UINT32_MAX || term.owner != term.reverse ||
        (term.net && (expected == specifyTermSignals.end() ||
                      expected->second != term.net)))
      return false;
  }
  for (auto [owner, formal] : letFormalProofs) {
    auto defaulted = letFormalOwners.find(owner);
    if (formal == UINT32_MAX) {
      if (defaulted == letFormalOwners.end())
        return false;
      continue;
    }
    auto target = letFormalOwners.find(formal);
    if (target == letFormalOwners.end())
      return false;
    if (defaulted == letFormalOwners.end()) {
      if (target->second.first != owner)
        return false;
    } else if (target->second.first != defaulted->second.first ||
               target->second.second >= defaulted->second.second) {
      return false;
    }
  }
  for (auto [owner, scope] : lexicalCallScopes) {
    if (objectReferenceVPIKind(database, owner) ==
        uint32_t(talos::reflection::VPIObjectKind::PropertySpec)) {
      auto parent = assertionLexicalParents.find(owner);
      if (parent == assertionLexicalParents.end())
        return false;
      owner = parent->second;
    }
    auto lexical = assertionDeclarationScopes.find(owner);
    if (lexical == assertionDeclarationScopes.end() || lexical->second != scope)
      return false;
  }
  for (auto [owner, declarationObject] : assertionLexicalUses) {
    using Kind = talos::reflection::VPIObjectKind;
    Kind kind = static_cast<Kind>(objectReferenceVPIKind(database, owner));
    // At most a property instance and specification intervene between the
    // root expression slot and its lexical declaration.
    for (unsigned depth = 0; depth != 2 && (kind == Kind::PropertySpec ||
                                            kind == Kind::PropertyInst);
         ++depth) {
      auto parent = assertionLexicalParents.find(owner);
      if (parent == assertionLexicalParents.end())
        return false;
      owner = parent->second;
      kind = static_cast<Kind>(objectReferenceVPIKind(database, owner));
    }
    auto declaration = assertionLexicalParents.find(declarationObject);
    if ((kind != Kind::PropertyDecl && kind != Kind::SequenceDecl) ||
        declaration == assertionLexicalParents.end() ||
        declaration->second != owner)
      return false;
  }
  // Older images can carry only one direction. When both exist they must
  // identify the same package, even if both packages share the physical root.
  for (const auto &[assertion, owner] : packageAssertionOwners)
    if (owner.inventory && owner.reverse && owner.inventory != owner.reverse)
      return false;
  // ParentScope also represents an effective enclosing scope. An indexed
  // member can therefore have an additional vpiModule/vpiInstance relation
  // that skips its immediate array container. Require the reverse relation
  // for every actual lexical child without rejecting those generated
  // enclosing-scope relations. Relation-index validation below separately
  // proves the member-to-array edge.
  if (!std::all_of(staticLexicalChildren.begin(), staticLexicalChildren.end(),
                   [&](uint64_t child) {
                     return staticLexicalParents.count(child) != 0;
                   }))
    return false;
  if (!std::all_of(unresolvedTypeParameters.begin(),
                   unresolvedTypeParameters.end(), [&](uint32_t parameter) {
                     auto parent = unresolvedParameterParents.find(parameter);
                     return parent != unresolvedParameterParents.end() &&
                            staticLexicalChildren.count(parent->second) != 0 &&
                            staticLexicalParents.count(parent->second) != 0;
                   }))
    return false;
  if (!std::all_of(unresolvedValueParameters.begin(),
                   unresolvedValueParameters.end(), [&](uint32_t parameter) {
                     auto parent = unresolvedParameterParents.find(parameter);
                     return parent != unresolvedParameterParents.end() &&
                            staticLexicalChildren.count(parent->second) != 0 &&
                            staticLexicalParents.count(parent->second) != 0;
                   }))
    return false;
  for (uint32_t storage : lexicalVariableStorage) {
    auto owner = lexicalVariableOwners.find(storage);
    auto scope = lexicalVariableScopes.find(storage);
    if (owner == lexicalVariableOwners.end() ||
        scope == lexicalVariableScopes.end() || owner->second != scope->second)
      return false;
  }
  if (foreachNullOwners.size() != foreachNulls.size() ||
      foreachCollections.size() != foreachSlotCounts.size())
    return false;
  for (const auto &[variable, function] : functionReturns) {
    auto automatic = frameLocalOwners.find(variable);
    auto persistent = lexicalVariableScopes.find(variable);
    if ((automatic != frameLocalOwners.end() &&
         automatic->second != function) ||
        (automatic == frameLocalOwners.end() &&
         (persistent == lexicalVariableScopes.end() ||
          persistent->second != function)))
      return false;
  }
  for (const auto &[owner, count] : foreachSlotCounts) {
    auto collection = foreachCollections.find(owner);
    uint32_t semanticIndex = 0;
    if (collection == foreachCollections.end() ||
        !findSemanticRootBinding(database, collection->second, semanticIndex))
      return false;
    uint32_t dimensions = 0;
    while (true) {
      const uint8_t *semantic = database.data + database.semanticTypes +
                                uint64_t{semanticIndex} * kSemanticTypeSize;
      uint32_t kind = read32(semantic) & UINT32_C(0xff);
      if (kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
          kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY)
        break;
      if (read32(semantic + 8) != 1 ||
          !(read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE))
        return false;
      ++dimensions;
      const uint8_t *child =
          database.data + database.semanticTypeEdges +
          uint64_t{read32(semantic + 4)} * kSemanticTypeEdgeSize;
      semanticIndex = read32(child);
    }
    // The bits of an element such as an int or a packed structure are one more
    // dimension (IEEE 1800-2023 12.7.3, 20.7).
    if (dimensions &&
        isVectorSemantic(read32(database.data + database.semanticTypes +
                                uint64_t{semanticIndex} * kSemanticTypeSize) &
                         UINT32_C(0xff)))
      ++dimensions;
    if (!count || count > dimensions)
      return false;
  }
  for (uint32_t local : frameLocals) {
    if (!frameLocalForward.count(local) || boundClassFields.count(local) ||
        boundEvents.count(local) || eventArrayStorage.count(local))
      return false;
    uint64_t localOffset = 0, scopeOffset = 0;
    if (!packedObjectReferenceOffset(database, local, localOffset) ||
        !packedFrameLocalScopeOffset(database, frameLocalOwners.at(local),
                                     scopeOffset))
      return false;
    const auto *scopeEdge = talos::reflection::findVPITraversal(
        objectReferenceVPIKind(database, localOffset),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::ScopeRel),
        talos::reflection::VPITraversalMode::Handle);
    if (scopeEdge &&
        talos::reflection::vpiObjectSetContains(
            scopeEdge->targets,
            isStatementOffset(database, scopeOffset)
                ? read16(database.data + scopeOffset + 36)
                : objectReferenceVPIKind(database, scopeOffset)) &&
        !frameLocalReverse.count(local))
      return false;
  }
  for (uint32_t property : sourceClassProperties) {
    auto owner = sourceClassPropertyOwners.find(property);
    if (owner == sourceClassPropertyOwners.end() ||
        boundClassFields.count(property) || boundEvents.count(property) ||
        eventArrayStorage.count(property))
      return false;
    uint64_t offset = 0;
    if (!packedObjectReferenceOffset(database, property, offset))
      return false;
    const auto *scopeEdge = talos::reflection::findVPITraversal(
        objectReferenceVPIKind(database, offset),
        static_cast<uint32_t>(talos::reflection::VPIRelationKind::ScopeRel),
        talos::reflection::VPITraversalMode::Handle);
    if (scopeEdge && talos::reflection::vpiObjectSetContains(
                         scopeEdge->targets,
                         static_cast<uint32_t>(
                             talos::reflection::VPIObjectKind::ClassDefn))) {
      auto scope = sourceClassPropertyScopes.find(property);
      if (scope == sourceClassPropertyScopes.end() ||
          scope->second != owner->second)
        return false;
    }
  }
  std::unordered_map<uint32_t, uint64_t> terminalInputCounts;
  for (uint32_t terminal : primitiveTerminals) {
    auto owner = terminalOwners.find(terminal);
    auto reverse = terminalPrimitives.find(terminal);
    if (owner == terminalOwners.end() || reverse == terminalPrimitives.end() ||
        owner->second != reverse->second)
      return false;
    terminalInputCounts[owner->second] += terminalDirections.at(terminal) == 1;
  }
  for (auto [owner, count] : terminalInputCounts) {
    uint64_t offset = 0;
    if (!packedObjectReferenceOffset(database, owner, offset) ||
        read64(database.data + offset + 56) != count)
      return false;
  }
  return true;
}

bool DatabaseValidator::checkTerminalDrivers() {
  // Bindings select the primitive's own immutable Driver records. Their
  // execution spans and complementary-bank pairing are checked again by the
  // bytecode inventory helper when a value is read.
  uint32_t previousTerminal = 0;
  for (uint64_t index = 0; index != database.terminalDriverBindingCount;
       ++index) {
    talos::reflection::TerminalDriverBindingView binding(
        database.data + database.terminalDriverBindings +
        index * kTerminalDriverBindingSize);
    uint32_t terminal = binding.getTerminalIndexAndTable();
    if ((index && terminal <= previousTerminal) ||
        !primitiveTerminals.count(terminal) ||
        terminalDirections.at(terminal) != 2)
      return false;
    previousTerminal = terminal;
    uint64_t primitiveOffset = 0;
    if (!packedObjectReferenceOffset(database, terminalOwners.at(terminal),
                                     primitiveOffset))
      return false;
    using Kind = talos::reflection::VPIObjectKind;
    uint32_t kind = objectReferenceVPIKind(database, primitiveOffset);
    if (kind != uint32_t(Kind::Gate) && kind != uint32_t(Kind::Udp))
      return false;
    uint32_t primitiveType = 0;
    if (kind == uint32_t(Kind::Gate)) {
      auto retained = primitiveTypes.find(terminalOwners.at(terminal));
      if (retained == primitiveTypes.end())
        return false;
      primitiveType = retained->second;
      const auto *descriptor =
          talos::reflection::findVPIBuiltinPrimitive(primitiveType);
      if (!descriptor || descriptor->objectKind != uint32_t(Kind::Gate))
        return false;
    }
    bool conditional = primitiveType >= 9 && primitiveType <= 12;
    uint64_t scope = read64(database.data + primitiveOffset + 16);
    auto driver = [&](uint32_t object,
                      bool *fourState = nullptr) -> const uint8_t * {
      if (object >= database.objectCount)
        return nullptr;
      const uint8_t *record =
          database.data + database.objects + uint64_t{object} * kObjectSize;
      uint64_t type = read64(record + 48);
      if (recordKind(record) != TALOS_RT_DESIGN_RECORD_DRIVER ||
          read64(record + 16) != scope || !isTypeOffset(database, type) ||
          binding.getBitOffset() >= read64(record + 56))
        return nullptr;
      // The offset is relative to the driver root. It must reach a packed leaf
      // and not the padding of an unpacked type. The members of a union share
      // their bits, so any of them can name the leaf.
      std::vector<std::pair<uint64_t, uint64_t>> pending{
          {type, binding.getBitOffset()}};
      for (size_t next = 0; next != pending.size(); ++next) {
        auto [offset, bit] = pending[next];
        const uint8_t *physical = database.data + offset;
        uint32_t encoded = read32(physical + 4);
        uint32_t kind = encoded & UINT32_C(0xff);
        uint64_t width = read64(physical + 8);
        if (bit >= width)
          continue;
        if (kind == TALOS_RT_DESIGN_TYPE_SCALAR ||
            ((encoded >> 8) & TALOS_RT_DESIGN_TYPE_PACKED)) {
          if (fourState)
            *fourState =
                ((encoded >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
          return record;
        }
        auto add = [&](uint64_t type, uint64_t bit) {
          std::pair<uint64_t, uint64_t> part{type, bit};
          if (std::find(pending.begin(), pending.end(), part) == pending.end())
            pending.push_back(part);
        };
        if (kind == TALOS_RT_DESIGN_TYPE_ARRAY) {
          uint64_t extent = 0;
          if (!rangeExtent(physical, extent))
            return nullptr;
          // checkTypes proved that the stride is integral and nonzero.
          add(read64(physical + 32), bit % (width / extent));
          continue;
        }
        uint64_t field = read64(physical + 40);
        for (uint64_t count = read64(physical + 48); count; --count) {
          const uint8_t *member = database.data + field;
          uint64_t low = read64(member + 64);
          if (bit >= low && bit - low < read64(member + 8))
            add(read64(member + 32), bit - low);
          field += kTypeSize;
        }
      }
      return nullptr;
    };
    bool lowFourState = true;
    const uint8_t *low = driver(binding.getLowDriverIndex(), &lowFourState);
    if (!low)
      return false;
    uint32_t highIndex = binding.getHighDriverIndex();
    if (conditional ? (highIndex == UINT32_MAX && lowFourState)
                    : (highIndex != UINT32_MAX))
      return false;
    if (highIndex != UINT32_MAX) {
      const uint8_t *high = driver(highIndex);
      if (!high || highIndex == binding.getLowDriverIndex() ||
          read64(low + 48) != read64(high + 48) ||
          read64(low + 56) != read64(high + 56))
        return false;
    }
  }
  return true;
}

bool DatabaseValidator::checkUnresolvedAliases() {
  // Rootless typedefs retain a distinct identity and terminate at an unresolved
  // parameter of the same lexical class. Memoized iterative walks reject cycles
  // without recursively consuming the host stack on an untrusted image.
  std::unordered_set<uint32_t> provenUnresolvedAliases;
  for (uint32_t alias : unresolvedTypeAliases) {
    std::vector<uint32_t> path;
    std::unordered_set<uint32_t> visiting;
    uint32_t cursor = alias;
    auto owner = unresolvedAliasOwners.find(alias);
    if (owner == unresolvedAliasOwners.end())
      return false;
    while (unresolvedTypeAliases.count(cursor)) {
      auto aliasOwner = unresolvedAliasOwners.find(cursor);
      auto scope = unresolvedAliasScopes.find(cursor);
      auto target = unresolvedAliasTargets.find(cursor);
      if (aliasOwner == unresolvedAliasOwners.end() ||
          aliasOwner->second != owner->second ||
          scope == unresolvedAliasScopes.end() ||
          scope->second != owner->second ||
          target == unresolvedAliasTargets.end())
        return false;
      if (provenUnresolvedAliases.count(cursor))
        break;
      if (!visiting.insert(cursor).second)
        return false;
      path.push_back(cursor);
      cursor = target->second;
    }
    if (!unresolvedTypeAliases.count(cursor)) {
      auto parent = unresolvedParameterParents.find(cursor);
      if (!unresolvedTypeParameters.count(cursor) ||
          parent == unresolvedParameterParents.end() ||
          parent->second != lexicalPair(owner->second, cursor))
        return false;
    }
    provenUnresolvedAliases.insert(path.begin(), path.end());
  }
  return true;
}

bool DatabaseValidator::checkExpressionTrees() {
  // Each occurrence belongs to exactly one acyclic tree rooted in a precise
  // parameter default. Cache roots while following parent links so shared
  // suffixes are checked once, including maliciously deep images.
  std::unordered_map<uint32_t, uint32_t> expressionRoots;
  for (uint32_t expression : sourceExpressionObjects) {
    std::vector<uint32_t> path;
    std::unordered_set<uint32_t> visiting;
    uint32_t cursor = expression;
    uint32_t root = 0;
    while (true) {
      auto known = expressionRoots.find(cursor);
      if (known != expressionRoots.end()) {
        root = known->second;
        break;
      }
      if (!visiting.insert(cursor).second)
        return false;
      path.push_back(cursor);
      auto parent = expressionParents.find(cursor);
      if (parent == expressionParents.end())
        return false;
      cursor = parent->second;
      if (sourceExpressionObjects.count(cursor) == 0) {
        if (parameterPositions.count(cursor) == 0 &&
            explicitClassAssignments.count(cursor) == 0)
          return false;
        root = cursor;
        break;
      }
    }
    for (uint32_t node : path)
      expressionRoots.emplace(node, root);
  }
  for (const auto &[expression, operation] : sourceExpressionOperators) {
    const auto *descriptor =
        talos::reflection::findVPISourceOperator(operation);
    if (!descriptor || expressionOperandCounts[expression] != descriptor->arity)
      return false;
  }
  for (const auto &[source, reference] : expressionReferences) {
    auto known = expressionRoots.find(source);
    uint32_t root = known == expressionRoots.end() ? source : known->second;
    auto declaration = parameterPositions.find(root);
    auto target = parameterPositions.find(reference);
    if (explicitClassAssignments.count(root)) {
      auto actualScope = actualScopes.find(root);
      auto lexicalScope = actualScope == actualScopes.end()
                              ? lexicalClassScopes.end()
                              : lexicalClassScopes.find(actualScope->second);
      if (lexicalScope == lexicalClassScopes.end() ||
          target == parameterPositions.end() ||
          target->second.first != lexicalScope->second ||
          namedParameters.count(reference) == 0)
        return false;
      for (uint64_t index = 0; index != database.fixedPropertyCount; ++index) {
        const uint8_t *property = database.data + database.fixedProperties +
                                  index * kFixedPropertySize;
        if (read32(property) == reference && read16(property + 4) == 70 &&
            read64(property + 8))
          return false;
      }
      continue;
    }
    if (declaration == parameterPositions.end() ||
        target == parameterPositions.end() ||
        declaration->second.first != target->second.first ||
        target->second.second >= declaration->second.second ||
        namedParameters.count(reference) == 0)
      return false;
  }
  if (!std::all_of(classMemberParents.begin(), classMemberParents.end(),
                   [&](uint64_t member) {
                     return staticLexicalParents.count(member) != 0;
                   }))
    return false;
  if (!std::all_of(modportParents.begin(), modportParents.end(),
                   [&](uint64_t modport) {
                     return staticLexicalChildren.count(modport) != 0 &&
                            staticLexicalParents.count(modport) != 0;
                   }))
    return false;
  if (haveStatementContainment &&
      std::any_of(incomingRelations.begin(), incomingRelations.end(),
                  [](const IncomingRelation &incoming) {
                    return incoming.modeMask == 0;
                  }))
    return false;

  for (auto [owner, arity] : primitiveDelayArities) {
    using namespace talos::reflection;
    uint64_t offset = 0;
    if (!packedObjectReferenceOffset(database, owner, offset))
      return false;
    uint32_t kind = objectReferenceVPIKind(database, offset);
    if (vpiObjectSetContains(VPIObjectSetID::PrimitiveConcreteObjects, kind)) {
      if (!validPrimitiveDelayArity(owner, kind, arity))
        return false;
    } else if (unpackTableIndexKind(owner) != TableKind::Object) {
      // Arrays must have an indexed member table for the subtype proof below.
      return false;
    }
  }
  return true;
}

bool DatabaseValidator::checkRelationIndex() {
  std::unordered_set<uint32_t> checkedEventArrays;
  std::vector<bool> relationIndexedObjects(database.objectCount, false);
  std::vector<bool> usedDimensions(database.relationIndexDimensionCount, false);
  std::vector<bool> usedKeys(database.relationIndexKeyCount, false);
  uint32_t previousRelationIndexObject = 0;
  for (uint32_t index = 0; index != database.relationIndexCount; ++index) {
    const uint8_t *entry = database.data + database.relationIndices +
                           uint64_t{index} * kRelationIndexSize;
    uint32_t objectIndex = read32(entry);
    uint32_t firstDimension = read32(entry + 4);
    uint16_t dimensionCount = read16(entry + 8);
    uint16_t flags = read16(entry + 10);
    uint32_t firstKey = read32(entry + 12);
    uint32_t firstOrdinalKey = read32(entry + 16);
    if (objectIndex >= database.objectCount || dimensionCount == 0 ||
        (index != 0 && objectIndex <= previousRelationIndexObject) ||
        relationIndexedObjects[objectIndex])
      return false;
    previousRelationIndexObject = objectIndex;
    relationIndexedObjects[objectIndex] = true;
    const uint8_t *object =
        database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
    uint32_t vpiKind = recordVPIKind(object);
    const auto *access = talos::reflection::findVPIIndexedAccess(vpiKind);
    using VPIKind = talos::reflection::VPIObjectKind;
    bool primitiveArray =
        vpiKind == static_cast<uint32_t>(VPIKind::GateArray) ||
        vpiKind == static_cast<uint32_t>(VPIKind::SwitchArray) ||
        vpiKind == static_cast<uint32_t>(VPIKind::UdpArray);
    uint64_t elementCount = read64(object + 56);
    bool sparse = flags == 1;
    bool generateArray =
        vpiKind == static_cast<uint32_t>(VPIKind::GenScopeArray);
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        read64(object + 48) != 0 || (!sparse && elementCount == 0) ||
        elementCount > UINT32_MAX || !access ||
        access->accessKind !=
            talos::reflection::VPIIndexedAccessKind::RelationElement ||
        (flags != 0 && !sparse))
      return false;
    if (sparse != generateArray)
      return false;
    if (primitiveArray && (sparse || dimensionCount != 1))
      return false;

    uint64_t firstRelation = lowerBoundRelation(
        database, talos::reflection::TableKind::Object, objectIndex,
        static_cast<uint16_t>(access->relationSelector), true);
    bool hasRelation =
        firstRelation != database.relationCount &&
        relationMatches(relationAt(database, firstRelation),
                        talos::reflection::TableKind::Object, objectIndex,
                        static_cast<uint16_t>(access->relationSelector), true);
    if ((elementCount == 0 && hasRelation) ||
        (elementCount != 0 &&
         (!hasRelation ||
          upperBoundRelation(database, firstRelation,
                             talos::reflection::TableKind::Object, objectIndex,
                             static_cast<uint16_t>(access->relationSelector),
                             true) -
                  firstRelation !=
              elementCount)))
      return false;

    if (sparse) {
      if (dimensionCount != 1 || firstDimension != UINT32_MAX ||
          firstKey > database.relationIndexKeyCount ||
          elementCount > database.relationIndexKeyCount - firstKey ||
          firstOrdinalKey > database.relationIndexKeyCount ||
          elementCount > database.relationIndexKeyCount - firstOrdinalKey ||
          readI64(object + 64) != 0 || readI64(object + 72) != 0)
        return false;
      std::vector<bool> ordinals(static_cast<size_t>(elementCount), false);
      std::vector<int64_t> valuesByOrdinal(static_cast<size_t>(elementCount));
      int64_t previousKey = 0;
      for (uint32_t key = 0; key != elementCount; ++key) {
        uint32_t keyIndex = firstKey + key;
        if (usedKeys[keyIndex])
          return false;
        usedKeys[keyIndex] = true;
        const uint8_t *keyRecord = database.data + database.relationIndexKeys +
                                   uint64_t{keyIndex} * kRelationIndexKeySize;
        int64_t value = readI64(keyRecord);
        uint32_t ordinal = read32(keyRecord + 8);
        if ((key != 0 && value <= previousKey) || ordinal >= elementCount ||
            ordinals[ordinal])
          return false;
        previousKey = value;
        ordinals[ordinal] = true;
        valuesByOrdinal[ordinal] = value;
      }
      for (uint32_t ordinal = 0; ordinal != elementCount; ++ordinal) {
        uint32_t keyIndex = firstOrdinalKey + ordinal;
        if (usedKeys[keyIndex])
          return false;
        usedKeys[keyIndex] = true;
        const uint8_t *keyRecord = database.data + database.relationIndexKeys +
                                   uint64_t{keyIndex} * kRelationIndexKeySize;
        if (read32(keyRecord + 8) != ordinal ||
            readI64(keyRecord) != valuesByOrdinal[ordinal])
          return false;
      }
      continue;
    }

    if (firstDimension > database.relationIndexDimensionCount ||
        dimensionCount >
            database.relationIndexDimensionCount - firstDimension ||
        firstKey != UINT32_MAX || firstOrdinalKey != UINT32_MAX)
      return false;
    uint32_t packedArray = 0;
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, objectIndex, packedArray))
      return false;
    auto eventStorage = eventArrayStorage.find(packedArray);
    uint64_t eventPhysical = 0;
    uint32_t eventSemantic = UINT32_MAX, storageSemantic = UINT32_MAX;
    if (eventStorage != eventArrayStorage.end()) {
      uint32_t packedStorage = 0;
      if (!packedObjectReferenceForCursor(database, eventStorage->second,
                                          packedStorage) ||
          !findSemanticRootBinding(database, packedArray, eventSemantic) ||
          !findSemanticRootBinding(database, packedStorage, storageSemantic))
        return false;
      eventPhysical = read64(database.data + eventStorage->second + 48);
      checkedEventArrays.insert(packedArray);
    }
    uint64_t product = 1;
    for (uint32_t dimension = 0; dimension != dimensionCount; ++dimension) {
      uint32_t dimensionIndex = firstDimension + dimension;
      if (usedDimensions[dimensionIndex])
        return false;
      usedDimensions[dimensionIndex] = true;
      const uint8_t *range =
          database.data + database.relationIndexDimensions +
          uint64_t{dimensionIndex} * kRelationIndexDimensionSize;
      int64_t left = readI64(range);
      int64_t right = readI64(range + 8);
      uint64_t distance =
          left >= right
              ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
              : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
      if (distance == UINT64_MAX || distance + 1 > UINT32_MAX ||
          product > UINT32_MAX / (distance + 1))
        return false;
      product *= distance + 1;
      if (eventStorage != eventArrayStorage.end()) {
        const uint8_t *physical = database.data + eventPhysical;
        const uint8_t *semantic = semanticRecord(eventSemantic);
        const uint8_t *stored = semanticRecord(storageSemantic);
        if (read32(physical + 4) != TALOS_RT_DESIGN_TYPE_ARRAY ||
            readI64(physical + 16) != left || readI64(physical + 24) != right ||
            (read32(semantic) & UINT32_C(0xff)) !=
                TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
            (read32(stored) & UINT32_C(0xff)) !=
                TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
            readI64(semantic + 32) != left || readI64(semantic + 40) != right ||
            readI64(stored + 32) != left || readI64(stored + 40) != right)
          return false;
        // The physical type validator proves each dimension has an integral
        // stride that contains its child; padding is preserved, not guessed.
        eventPhysical = read64(physical + 32);
        eventSemantic =
            read32(database.data + database.semanticTypeEdges +
                   uint64_t{read32(semantic + 4)} * kSemanticTypeEdgeSize);
        storageSemantic =
            read32(database.data + database.semanticTypeEdges +
                   uint64_t{read32(stored + 4)} * kSemanticTypeEdgeSize);
      }
      if (dimension == 0 &&
          (readI64(object + 64) != left || readI64(object + 72) != right))
        return false;
    }
    if (product != elementCount)
      return false;
    if (eventStorage != eventArrayStorage.end()) {
      const uint8_t *physical = database.data + eventPhysical;
      if (read32(physical + 4) != TALOS_RT_DESIGN_TYPE_SCALAR ||
          read64(physical + 8) != 64 ||
          (read32(semanticRecord(eventSemantic)) & UINT32_C(0xff)) !=
              TALOS_RT_DESIGN_SEMANTIC_EVENT ||
          (read32(semanticRecord(storageSemantic)) & UINT32_C(0xff)) !=
              TALOS_RT_DESIGN_SEMANTIC_EVENT)
        return false;
    }
  }
  if (checkedEventArrays.size() != eventArrayStorage.size())
    return false;
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    const auto *access =
        talos::reflection::findVPIIndexedAccess(recordVPIKind(object));
    // A typed class event array uses its field's physical array shape and
    // receiver binding. Lexical event arrays instead own relation-index
    // members; the two representations cannot describe the same object.
    bool classEventArray =
        recordVPIKind(object) ==
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::NamedEventArray) &&
        boundClassFields.count(
            relationEndpoint(talos::reflection::TableKind::Object, index)) != 0;
    bool requiresIndex =
        recordKind(object) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        !classEventArray &&
        !sourceClassProperties.count(
            relationEndpoint(talos::reflection::TableKind::Object, index)) &&
        !frameLocals.count(
            relationEndpoint(talos::reflection::TableKind::Object, index)) &&
        access &&
        access->accessKind ==
            talos::reflection::VPIIndexedAccessKind::RelationElement;
    if (requiresIndex != relationIndexedObjects[index])
      return false;
  }
  if (std::any_of(usedDimensions.begin(), usedDimensions.end(),
                  [](bool used) { return !used; }) ||
      std::any_of(usedKeys.begin(), usedKeys.end(),
                  [](bool used) { return !used; }))
    return false;
  uint64_t indexedElementCount = 0;
  for (uint32_t index = 0; index != database.relationIndexCount; ++index) {
    const uint8_t *entry = database.data + database.relationIndices +
                           uint64_t{index} * kRelationIndexSize;
    uint32_t objectIndex = read32(entry);
    indexedElementCount += read64(database.data + database.objects +
                                  uint64_t{objectIndex} * kObjectSize + 56);
  }
  if (indexedElementCount != database.relationIndexMemberCount)
    return false;
  uint32_t previousMemberTarget = 0;
  for (uint32_t index = 0; index != database.relationIndexMemberCount;
       ++index) {
    const uint8_t *member = database.data + database.relationIndexMembers +
                            uint64_t{index} * kRelationIndexMemberSize;
    uint32_t packedTarget = read32(member);
    uint32_t relationIndex = read32(member + 4);
    uint32_t ordinal = read32(member + 8);
    if ((index != 0 && packedTarget <= previousMemberTarget) ||
        relationIndex >= database.relationIndexCount)
      return false;
    previousMemberTarget = packedTarget;
    auto targetTable = talos::reflection::unpackTableIndexKind(packedTarget);
    uint32_t targetIndex = talos::reflection::unpackTableIndex(packedTarget);
    if ((targetTable == talos::reflection::TableKind::Scope
             ? targetIndex >= database.scopeCount
         : targetTable == talos::reflection::TableKind::Object
             ? targetIndex >= database.objectCount
             : true))
      return false;
    const uint8_t *relationIndexRecord =
        database.data + database.relationIndices +
        uint64_t{relationIndex} * kRelationIndexSize;
    uint32_t sourceIndex = read32(relationIndexRecord);
    const uint8_t *source =
        database.data + database.objects + uint64_t{sourceIndex} * kObjectSize;
    uint64_t elementCount = read64(source + 56);
    uint32_t sourceKind = recordVPIKind(source);
    const uint8_t *target =
        database.data +
        (targetTable == talos::reflection::TableKind::Scope
             ? database.scopes + uint64_t{targetIndex} * kScopeSize
             : database.objects + uint64_t{targetIndex} * kObjectSize);
    uint32_t targetKind = recordVPIKind(target);
    // IEEE 1800-2023 28.3. A primitive's array dimensions are part of its
    // instance name, so a member of a primitive array is always named.
    if (talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::PrimitiveConcreteObjects,
            targetKind)) {
      std::string_view name;
      if (!getString(database, read64(target + 40), name) || name.empty())
        return false;
    }
    const auto *access = talos::reflection::findVPIIndexedAccess(sourceKind);
    if (ordinal >= elementCount || !access)
      return false;
    uint64_t firstRelation = lowerBoundRelation(
        database, talos::reflection::TableKind::Object, sourceIndex,
        static_cast<uint16_t>(access->relationSelector), true);
    if (firstRelation >= database.relationCount ||
        relationAt(database, firstRelation + ordinal)
                .getTargetIndexAndTable() != packedTarget)
      return false;
    uint32_t packedArray = 0;
    if (!talos::reflection::tryPackTableIndex(
            talos::reflection::TableKind::Object, sourceIndex, packedArray))
      return false;
    if (!primitiveDelayArities.empty() &&
        talos::reflection::isVPIPrimitiveDelayOwner(sourceKind)) {
      auto arity = primitiveDelayArities.find(packedArray);
      if (arity != primitiveDelayArities.end() &&
          !validPrimitiveDelayArity(packedTarget, targetKind, arity->second))
        return false;
    }
    if (eventArrayStorage.count(packedArray) != 0 &&
        boundEvents.count(packedTarget) != 0)
      return false;
    if (targetTable == talos::reflection::TableKind::Scope &&
        (read32(target + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR)) {
      uint64_t &proof = generatedInstanceProofs[targetIndex];
      if (!generatedInstanceArrays[sourceIndex] || proof != UINT64_MAX ||
          read64(source + 16) != read64(target + 16))
        return false;
      proof = (uint64_t{packedArray} << 2) | instanceProof;
    }
    auto [firstEdge, lastEdge] = traversalRange(targetKind);
    for (auto edgeIterator = firstEdge; edgeIterator != lastEdge; ++edgeIterator) {
      const auto &edge = *edgeIterator;
      if (edge.mode != talos::reflection::VPITraversalMode::Handle ||
          edge.automaticRelation !=
              talos::reflection::VPIAutomaticRelation::IndexedContainer ||
          !talos::reflection::vpiObjectSetContains(edge.targets, sourceKind))
        continue;
      uint64_t reverse =
          lowerBoundRelation(database, targetTable, targetIndex,
                             static_cast<uint16_t>(edge.selector), false);
      if (reverse == database.relationCount ||
          !relationMatches(relationAt(database, reverse), targetTable,
                           targetIndex, static_cast<uint16_t>(edge.selector),
                           false) ||
          relationAt(database, reverse).getTargetIndexAndTable() != packedArray)
        return false;
    }
  }

  for (uint64_t index = 0; index != generatedInstanceProofs.size(); ++index) {
    const uint8_t *scope = database.data + database.scopes + index * kScopeSize;
    uint64_t proof = generatedInstanceProofs[index];
    if ((read32(scope + 4) & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) &&
        (proof == UINT64_MAX || (proof & instanceProof) != instanceProof))
      return false;
  }
  return true;
}

bool DatabaseValidator::checkNameIndex() {
  uint64_t previousHash = 0;
  std::string_view previousName;
  std::vector<bool> indexedScopes(database.scopeCount);
  indexedObjects = std::vector<bool>(database.objectCount);
  std::vector<bool> indexedStatics(database.staticObjectCount);
  indexedNames.reserve(static_cast<size_t>(database.indexCount));
  for (uint64_t index = 0; index != database.indexCount; ++index) {
    const uint8_t *entry = database.data + database.index + index * kIndexSize;
    uint64_t hash = read64(entry);
    std::string_view name;
    if (!getString(database, read64(entry + 8), name) || name.empty())
      return false;
    const uint8_t *record;
    uint64_t recordOffset = read64(entry + 16);
    uint64_t recordName = 0;
    std::vector<bool> *membership;
    uint64_t ordinal;
    if (isStaticObjectOffset(database, recordOffset)) {
      membership = &indexedStatics;
      ordinal = (recordOffset - database.staticObjects) / kStaticObjectSize;
      record = database.data + recordOffset;
      uint32_t relativeName = read32(record + 16);
      if (relativeName == 0 || relativeName >= database.stringSize)
        return false;
      recordName = database.strings + relativeName;
    } else {
      uint32_t kind = 0;
      if (!getRecord(database, recordOffset, record, kind) ||
          kind == TALOS_RT_DESIGN_RECORD_TYPE)
        return false;
      if (kind == TALOS_RT_DESIGN_RECORD_SCOPE) {
        membership = &indexedScopes;
        ordinal = (recordOffset - database.scopes) / kScopeSize;
      } else {
        membership = &indexedObjects;
        ordinal = (recordOffset - database.objects) / kObjectSize;
      }
      recordName = read64(record + 40);
      if (kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          (read32(record + 4) & TALOS_RT_DESIGN_CAP_FRAME_LOCAL))
        return false;
    }
    if (hash != nameHash(reinterpret_cast<const uint8_t *>(name.data()),
                         name.size()) ||
        (*membership)[ordinal] ||
        !indexedNames.emplace(read64(entry + 8), recordOffset).second ||
        recordName != read64(entry + 8) ||
        (index != 0 && (hash < previousHash ||
                        (hash == previousHash && name <= previousName))))
      return false;
    (*membership)[ordinal] = true;
    previousHash = hash;
    previousName = name;
  }
  if (std::find(indexedScopes.begin(), indexedScopes.end(), false) !=
      indexedScopes.end())
    return false;
  for (uint64_t index = 0; index != database.staticObjectCount; ++index) {
    uint64_t offset = database.staticObjects + index * kStaticObjectSize;
    uint32_t name = read32(database.data + offset + 16);
    bool indexed = indexedStatics[index];
    bool localName =
        talos::reflection::hasVPILocalDeclarationDirection(
            read16(database.data + offset + 28)) ||
        read16(database.data + offset + 28) ==
            uint32_t(talos::reflection::VPIObjectKind::Attribute) ||
        read16(database.data + offset + 28) ==
            uint32_t(talos::reflection::VPIObjectKind::IODecl) ||
        read16(database.data + offset + 28) ==
            uint32_t(talos::reflection::VPIObjectKind::RefObj) ||
        (read16(database.data + offset + 30) &
         TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL);
    // A compilation-unit name can be shared by multiple objects. New images
    // omit these index entries. Older images may still contain one.
    bool hasName = name != 0 && !localName;
    if (indexed && !hasName)
      return false;
    if (!indexed && hasName) {
      std::string_view displayName;
      uint32_t scope = read32(database.data + offset + 8);
      if (database.scopes + uint64_t{scope} * kScopeSize != database.root ||
          !getRelativeString(name, displayName) ||
          !talos::reflection::isVPICompilationUnitName(displayName))
        return false;
    }
    if (indexed)
      reachableStatic[index] = true;
  }
  return true;
}

bool DatabaseValidator::checkStaticReachability() {
  // Compact identities are not part of the physical child chain. Every one
  // must therefore be discoverable either by name or by following relations
  // from another discoverable record; an unreachable relation cycle does not
  // make its members queryable.
  std::vector<uint32_t> pendingStatic;
  for (uint32_t index = 0; index != database.staticObjectCount; ++index)
    if (reachableStatic[index])
      pendingStatic.push_back(index);
  while (!pendingStatic.empty()) {
    uint32_t source = pendingStatic.back();
    pendingStatic.pop_back();
    uint32_t first = firstStaticSuccessor[source];
    if (first == UINT32_MAX)
      continue;
    for (uint32_t edge = 0; edge != staticSuccessorCount[source]; ++edge) {
      uint32_t target = staticSuccessors[first + edge];
      if (!reachableStatic[target]) {
        reachableStatic[target] = true;
        pendingStatic.push_back(target);
      }
    }
  }
  for (uint32_t index = 0; index != database.expressionAttributeCount;
       ++index) {
    using namespace talos::reflection;
    auto entry = expressionAttributeAt(database, index);
    uint32_t rootOwner = read32(expressionRoot(database, entry.getRoot()));
    uint32_t attribute = 0;
    if (!tryPackTableIndex(TableKind::StaticObject, entry.getObject(),
                           attribute) ||
        attributeOwners.count(attribute) ||
        (unpackTableIndexKind(rootOwner) == TableKind::StaticObject &&
         !reachableStatic[unpackTableIndex(rootOwner)]))
      return false;
    reachableStatic[entry.getObject()] = true;
  }
  if (std::find(reachableStatic.begin(), reachableStatic.end(), false) !=
      reachableStatic.end())
    return false;
  return true;
}

bool DatabaseValidator::checkEnumsAndPorts() {
  const talos::reflection::VPITraversalDescriptor *portConnectionEdge = nullptr;
  for (const auto &edge : talos::reflection::vpiTraversals) {
    if (edge.sourceType !=
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::Port) ||
        edge.automaticRelation !=
            talos::reflection::VPIAutomaticRelation::DirectPortConnection)
      continue;
    if (portConnectionEdge)
      return false;
    portConnectionEdge = &edge;
  }
  if (!portConnectionEdge ||
      portConnectionEdge->mode != talos::reflection::VPITraversalMode::Handle)
    return false;
  auto lowConnectionTarget = [&](uint32_t sourceIndex, uint32_t &targetIndex) {
    uint64_t relationIndex = lowerBoundRelation(
        database, talos::reflection::TableKind::Object, sourceIndex,
        static_cast<uint16_t>(portConnectionEdge->selector), false);
    if (relationIndex == database.relationCount)
      return false;
    auto relation = relationAt(database, relationIndex);
    if (!relationMatches(
            relation, talos::reflection::TableKind::Object, sourceIndex,
            static_cast<uint16_t>(portConnectionEdge->selector), false) ||
        talos::reflection::unpackTableIndexKind(
            relation.getTargetIndexAndTable()) !=
            talos::reflection::TableKind::Object)
      return false;
    targetIndex =
        talos::reflection::unpackTableIndex(relation.getTargetIndexAndTable());
    return true;
  };
  // talos::reflection::isUnnamedBlockItemScope, read from the record's
  // vpiScope relation.
  auto unnamedBlockItem = [&](uint32_t index) {
    constexpr uint16_t scopeSelector =
        static_cast<uint16_t>(talos::reflection::VPIRelationKind::ScopeRel);
    uint64_t row =
        lowerBoundRelation(database, talos::reflection::TableKind::Object,
                           index, scopeSelector, false);
    if (row == database.relationCount)
      return false;
    auto relation = relationAt(database, row);
    if (!relationMatches(relation, talos::reflection::TableKind::Object, index,
                         scopeSelector, false))
      return false;
    uint32_t target = relation.getTargetIndexAndTable();
    auto scopeTable = talos::reflection::unpackTableIndexKind(target);
    uint32_t scopeIndex = talos::reflection::unpackTableIndex(target);
    return scopeTable == talos::reflection::TableKind::Statement &&
           scopeIndex < database.statementCount &&
           talos::reflection::isUnnamedBlockItemScope(
               scopeTable, talos::reflection::StatementView(
                               database.data + database.statements +
                               uint64_t{scopeIndex} * kStatementSize)
                               .getVPIKind());
  };
  for (uint64_t target : statementTypedefObjects)
    if (multipleTypedefOwners.count(target))
      return false;
  if (frozenEnumOwners.size() != frozenEnumConstants.size())
    return false;
  std::unordered_set<uint32_t> inventoriedEnumConstants;
  for (const auto &[owner, members] : frozenEnumInventories) {
    auto declaration = frozenEnumOwners.find(members.front());
    if (declaration == frozenEnumOwners.end())
      return false;
    uint32_t canonical = declaration->second;
    if (owner == canonical) {
      for (uint32_t member : members) {
        auto memberOwner = frozenEnumOwners.find(member);
        if (memberOwner == frozenEnumOwners.end() ||
            memberOwner->second != canonical ||
            !inventoriedEnumConstants.insert(member).second)
          return false;
      }
      continue;
    }
    uint32_t target = owner;
    for (size_t depth = 0; target != canonical; ++depth) {
      auto alias = enumAliasTargets.find(target);
      if (alias == enumAliasTargets.end() || depth == enumAliasTargets.size())
        return false;
      target = alias->second;
    }
    auto inventory = frozenEnumInventories.find(canonical);
    if (inventory == frozenEnumInventories.end() || inventory->second != members)
      return false;
  }
  if (inventoriedEnumConstants.size() != frozenEnumConstants.size())
    return false;
  // Whole-source ports require an exact generated vpiLowConn relation.
  // A same-name port is omitted from the index. Explicitly renamed whole
  // ports remain ordinary indexed records.
  for (uint64_t index = 0; index != database.objectCount; ++index) {
    uint64_t offset = database.objects + index * kObjectSize;
    const uint8_t *port = database.data + offset;
    bool indexed = indexedObjects[index];
    uint64_t refLowConnectionKey =
        (uint64_t{relationEndpoint(talos::reflection::TableKind::Object,
                                   static_cast<uint32_t>(index))}
         << 16) |
        static_cast<uint16_t>(talos::reflection::VPIRelationKind::LowConnRel);
    bool hasRefLowConnection =
        inverseConnectionKeys.find(refLowConnectionKey) !=
        inverseConnectionKeys.end();
    uint32_t caps = read32(port + 4);
    if (recordKind(port) == TALOS_RT_DESIGN_RECORD_NET &&
        (caps & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0 &&
        recordVPIKind(port) !=
            uint32_t(talos::reflection::VPIObjectKind::InterconnectNet) &&
        !lexicalNetDeclarations.count(static_cast<uint32_t>(index)))
      return false;
    bool isRefPort = (caps & TALOS_RT_DESIGN_CAP_PORT_REF) != 0;
    if (recordKind(port) == TALOS_RT_DESIGN_RECORD_PORT &&
        (isRefPort != hasRefLowConnection ||
         (isRefPort && (caps & TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE) != 0)))
      return false;
    if (indexed) {
      if (unnamedBlockItem(static_cast<uint32_t>(index)))
        return false;
      if (recordKind(port) == TALOS_RT_DESIGN_RECORD_PORT &&
          (read32(port + 4) & TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE) != 0 &&
          !hasRefLowConnection) {
        uint32_t targetIndex = 0;
        if (!lowConnectionTarget(static_cast<uint32_t>(index), targetIndex))
          return false;
      }
      continue;
    }
    // Compiler/runtime machinery is deliberately absent from the public name
    // index. Static records without the named-typespec capability are reached
    // exclusively through generated VPI relations (for example anonymous
    // typespecs and interface-type variants). A statically allocated class
    // field is indexed by its member declaration; its validated backing
    // storage must not create a second name-index identity. Statement-owned
    // typedefs likewise use their exact lexical scope; unnamed blocks may
    // share their enclosing function's display hierarchy.
    if ((caps & TALOS_RT_DESIGN_CAP_INTERNAL) != 0 ||
        classBackingStorage.count(offset) != 0 ||
        eventBackingStorage.count(offset) != 0 ||
        canonicalMethodObjects.count(offset) != 0 ||
        statementTypedefObjects.count(offset) != 0 ||
        (recordKind(port) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
         (caps & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) == 0))
      continue;
    if (read64(port + 16) == database.root) {
      std::string_view name;
      if (getString(database, read64(port + 40), name) &&
          talos::reflection::isVPICompilationUnitName(name))
        continue;
    }
    auto canonicalName = indexedNames.find(read64(port + 40));
    // Any other record without an index entry shares its display name with
    // the record that has the entry (a private compiler path, ClassPath.h).
    if (recordKind(port) != TALOS_RT_DESIGN_RECORD_PORT) {
      if (unnamedBlockItem(static_cast<uint32_t>(index)) ||
          canonicalName != indexedNames.end())
        continue;
      return false;
    }
    if (canonicalName == indexedNames.end() ||
        !isObjectOffset(database, canonicalName->second))
      return false;
    const uint8_t *canonical = database.data + canonicalName->second;
    if (!isWholePortConnection(port, canonical))
      return false;
    uint32_t sourceIndex = static_cast<uint32_t>(index);
    uint32_t targetIndex = 0;
    if ((!hasRefLowConnection &&
         !lowConnectionTarget(sourceIndex, targetIndex)) ||
        (!hasRefLowConnection &&
         targetIndex !=
             static_cast<uint32_t>((canonicalName->second - database.objects) /
                                   kObjectSize)))
      return false;
  }
  return true;
}
