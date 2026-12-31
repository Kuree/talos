//===- DesignDatabaseValidation.cpp - Database image validation -----------===//
//
// DatabaseValidator::run(), which validates the image once when it loads, and
// its sections for the scope tree, fixed properties, net runs and types.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

namespace {

bool recordKindSupportsVPI(uint32_t physicalKind, uint32_t vpiKind) {
  if (vpiKind == 0)
    return physicalKind == TALOS_RT_DESIGN_RECORD_DRIVER;
  const auto *descriptor = talos::reflection::findVPIObjectKind(vpiKind);
  if (!descriptor ||
      descriptor->role != talos::reflection::VPIObjectRole::Concrete)
    return false;
  auto hasFamily = [&](talos::reflection::VPIObjectFamily family) {
    return (descriptor->families & talos::reflection::vpiFamilyMask(family)) !=
           0;
  };
  using VPIKind = talos::reflection::VPIObjectKind;
  switch (physicalKind) {
  case TALOS_RT_DESIGN_RECORD_SCOPE:
    return hasFamily(talos::reflection::VPIObjectFamily::Scope);
  case TALOS_RT_DESIGN_RECORD_STORAGE:
    return hasFamily(talos::reflection::VPIObjectFamily::Variable);
  case TALOS_RT_DESIGN_RECORD_NET:
    return hasFamily(talos::reflection::VPIObjectFamily::Net);
  case TALOS_RT_DESIGN_RECORD_DRIVER:
    return false;
  case TALOS_RT_DESIGN_RECORD_PROCESS:
    return vpiKind == static_cast<uint16_t>(VPIKind::Initial) ||
           vpiKind == static_cast<uint16_t>(VPIKind::Final) ||
           vpiKind == static_cast<uint16_t>(VPIKind::Always) ||
           vpiKind == static_cast<uint16_t>(VPIKind::Task);
  case TALOS_RT_DESIGN_RECORD_FUNCTION:
    return vpiKind == static_cast<uint16_t>(VPIKind::Function);
  case TALOS_RT_DESIGN_RECORD_PORT:
    return vpiKind == static_cast<uint16_t>(VPIKind::Port);
  case TALOS_RT_DESIGN_RECORD_STATIC_OBJECT:
    return talos::reflection::vpiObjectSetContains(
               talos::reflection::VPIObjectSetID::StaticImageObjects,
               vpiKind) ||
           talos::reflection::vpiObjectSetContains(
               talos::reflection::VPIObjectSetID::DataVariableObjects, vpiKind);
  default:
    return false;
  }
}

} // namespace

uint64_t design::declarationFormalCount(const Database &database,
                                        uint32_t packedDecl, uint16_t formal) {
  using namespace talos::reflection;
  auto table = unpackTableIndexKind(packedDecl);
  uint32_t index = unpackTableIndex(packedDecl);
  uint64_t first = lowerBoundRelation(database, table, index, formal, true);
  return upperBoundRelation(database, first, table, index, formal, true) -
         first;
}

// The exact declaration link and ordered formals are in the relation index.
std::optional<uint64_t> design::propertyFormalCount(const Database &database,
                                                    uint32_t packedCall) {
  using namespace talos::reflection;
  auto callTable = unpackTableIndexKind(packedCall);
  uint32_t callIndex = unpackTableIndex(packedCall);
  constexpr uint16_t declaration = uint16_t(VPIObjectKind::PropertyDecl);
  uint64_t link =
      lowerBoundRelation(database, callTable, callIndex, declaration, false);
  if (link == database.relationCount ||
      !relationMatches(relationAt(database, link), callTable, callIndex,
                       declaration, false))
    return std::nullopt;
  return declarationFormalCount(
      database, relationAt(database, link).getTargetIndexAndTable(),
      uint16_t(VPIObjectKind::PropFormalDecl));
}

namespace {

bool validSource(const Database &database, uint64_t fileOffset,
                 uint64_t lineColumn) {
  if (fileOffset == 0)
    return lineColumn == 0;
  std::string_view file;
  return getString(database, fileOffset, file) && !file.empty() &&
         static_cast<uint32_t>(lineColumn >> 32) != 0 &&
         static_cast<uint32_t>(lineColumn) != 0;
}

} // namespace

uint32_t design::initializerSourceScope(const Database &database,
                                        uint32_t source) {
  using namespace talos::reflection;
  auto table = unpackTableIndexKind(source);
  auto index = unpackTableIndex(source);
  auto selector = static_cast<uint32_t>(VPIRelationKind::ScopeRel);
  uint64_t position =
      lowerBoundRelation(database, table, index, selector, false);
  if (position != database.relationCount) {
    auto relation = relationAt(database, position);
    if (relationMatches(relation, table, index, selector, false))
      return relation.getTargetIndexAndTable();
  }
  // IEEE 1800-2023 37.12, 37.27: a named event array has no vpiScope relation
  // of its own; its declaring scope owns it via vpiNamedEventArray.
  uint64_t offset = 0;
  if (!packedObjectReferenceOffset(database, source, offset) ||
      objectReferenceVPIKind(database, offset) !=
          static_cast<uint32_t>(VPIObjectKind::NamedEventArray))
    return UINT32_MAX;
  uint32_t found = UINT32_MAX;
  const uint16_t eventArraySelector =
      static_cast<uint16_t>(VPIObjectKind::NamedEventArray);
  for (uint64_t row = 0; row != database.relationCount; ++row) {
    auto relation = relationAt(database, row);
    uint16_t packedSource = relation.getSourceKindAndTable();
    if (!relationSourceIsIterate(packedSource) ||
        relation.getSelector() != eventArraySelector ||
        relation.getTargetIndexAndTable() != source)
      continue;
    const auto *owner =
        findVPIObjectKind(unpackRelationSourceKind(packedSource));
    if (!owner || !(owner->families & vpiFamilyMask(VPIObjectFamily::Scope)))
      continue;
    uint32_t packedOwner = 0;
    if (!tryPackTableIndex(unpackRelationSourceTable(packedSource),
                           relation.getSourceIndex(), packedOwner) ||
        found != UINT32_MAX)
      return UINT32_MAX;
    found = packedOwner;
  }
  return found;
}

bool design::validClockingDelayLiteral(const VPIFrozenValue &value) {
  using namespace talos::reflection;
  if (isVPIFloatingLiteral(value.kindAndFlags)) {
    constexpr uint64_t exponent = UINT64_C(0x7ff0000000000000);
    return value.payloadSize == 8 &&
           (read64(value.payload) & exponent) != exponent;
  }
  // A real parameter, finite and not less than zero.
  if (value.kindAndFlags == uint32_t(FrozenValueKind::Real)) {
    if (value.bitWidth == 32 && value.payloadSize == 4) {
      uint32_t bits = read32(value.payload);
      constexpr uint32_t exponent = UINT32_C(0x7f800000);
      return (bits & exponent) != exponent &&
             (bits >> 31 == 0 || bits == UINT32_C(1) << 31);
    }
    if (value.bitWidth == 64 && value.payloadSize == 8) {
      uint64_t bits = read64(value.payload);
      constexpr uint64_t exponent = UINT64_C(0x7ff0000000000000);
      return (bits & exponent) != exponent &&
             (bits >> 63 == 0 || bits == UINT64_C(1) << 63);
    }
    return false;
  }
  if (!value.bitWidth || (value.kindAndFlags & frozenValueKindMask) !=
                             uint32_t(FrozenValueKind::Packed))
    return false;
  uint64_t bytes = (value.bitWidth - 1) / 8 + 1;
  if (value.payloadSize != bytes * 2)
    return false;
  return (!(value.kindAndFlags & frozenValueSigned) ||
          !(value.payload[bytes - 1] & (1u << ((value.bitWidth - 1) % 8)))) &&
         std::all_of(value.payload + bytes, value.payload + bytes * 2,
                     [](uint8_t byte) { return byte == 0; });
}

bool DatabaseValidator::validParameterSourceFlags(uint32_t kind,
                                                  uint32_t caps) {
  using Kind = talos::reflection::VPIObjectKind;
  if ((caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER) != 0 &&
      (kind != static_cast<uint32_t>(Kind::TypeParameter) ||
       (caps & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) != 0))
    return false;
  if ((caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER) != 0 &&
      (kind != static_cast<uint32_t>(Kind::Parameter) ||
       (caps & TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) != 0))
    return false;
  return (caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT) == 0 ||
         kind == static_cast<uint32_t>(Kind::Parameter) ||
         kind == static_cast<uint32_t>(Kind::TypeParameter);
}

bool DatabaseValidator::isSourceExpressionKind(uint32_t kind) {
  using Kind = talos::reflection::VPIObjectKind;
  return kind == static_cast<uint32_t>(Kind::Constant) ||
         kind == static_cast<uint32_t>(Kind::Operation);
}

bool DatabaseValidator::getRelativeString(uint32_t relative,
                                          std::string_view &result) const {
  if (relative == 0 || relative >= database.stringSize)
    return false;
  return getString(database, database.strings + relative, result) &&
         !result.empty();
}

const uint8_t *DatabaseValidator::semanticRecord(uint32_t index) const {
  return database.data + database.semanticTypes +
         uint64_t{index} * kSemanticTypeSize;
}

bool DatabaseValidator::isBuiltinClassKind(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ||
         kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS;
}

uint32_t DatabaseValidator::relationEndpoint(talos::reflection::TableKind table,
                                             uint32_t index) {
  return (static_cast<uint32_t>(table) << 30) | index;
}

uint64_t DatabaseValidator::lexicalPair(uint32_t parent, uint32_t child) {
  return (uint64_t{parent} << 32) | child;
}

bool DatabaseValidator::validPrimitiveDelayArity(uint32_t owner, uint32_t kind,
                                                 unsigned arity) const {
  using namespace talos::reflection;
  if (kind == uint32_t(VPIObjectKind::Udp))
    return arity <= vpiPrimitiveDelayMaxArity(kind);
  auto subtype = primitiveTypes.find(owner);
  const auto *primitive = subtype == primitiveTypes.end()
                              ? nullptr
                              : findVPIBuiltinPrimitive(subtype->second);
  return primitive && primitive->objectKind == kind &&
         arity <= vpiPrimitiveDelayMaxArity(kind, subtype->second);
}

bool DatabaseValidator::run() {
  return checkRootAndCoverage() && checkScopeTree() && checkFixedProperties() &&
         checkResolvedNetTypes() && checkNetDelays() && checkTypes() &&
         checkSemanticTypes() && checkParameterRanges() && checkClassTypes() &&
         checkNormalizedTypes() && checkFrameLocals() && checkValueLayouts() &&
         checkEventsAndModports() && checkEventArrays() &&
         checkClassMembers() && checkLexicalVariables() &&
         checkFrozenValues() && checkStatements() && checkCallSites() &&
         checkStatementParents() && checkStaticObjects() &&
         checkDefinitions() && checkExpressions() &&
         checkDefinitionBindings() && checkMemberInstances() &&
         checkStatementSites() && checkRelations() && checkRelationProofs() &&
         checkTerminalDrivers() && checkUnresolvedAliases() &&
         checkExpressionTrees() && checkRelationIndex() && checkNameIndex() &&
         checkStaticReachability() && checkEnumsAndPorts() &&
         validateClassCallDispatch(database) &&
         validateCodeUnitScopes(database, fixedNames) &&
         validateInitializers(database) &&
         validateInterfaceCallDispatch(database, fixedNames) &&
         validateLexicalInheritance(database, fixedNames);
}

bool DatabaseValidator::checkRootAndCoverage() {
  if (database.scopeCount == 0 || !isScopeOffset(database, database.root))
    return false;
  if (auto bindings = coverageScopeTable(database); bindings.count) {
    using namespace talos::reflection;
    std::unordered_set<uint64_t> coverageIDs;
    uint64_t previousIndex = 0;
    for (uint64_t i = 0; i < bindings.count; ++i) {
      auto row = bindings.row(i);
      uint64_t index = row.getScopeIndex();
      if (index >= database.scopeCount || (i && index <= previousIndex) ||
          !row.getCoverageID() ||
          !coverageIDs.insert(row.getCoverageID()).second ||
          !vpiObjectSetContains(VPIObjectSetID::DefinitionInstanceObjects,
                                recordVPIKind(database.data + database.scopes +
                                              index * kScopeSize)))
        return false;
      previousIndex = index;
    }
  }
  return true;
}

bool DatabaseValidator::checkScopeTree() {
  std::array<std::unordered_set<uint64_t>,
             TALOS_RT_DESIGN_RECORD_STATIC_OBJECT + 1>
      stableIDs;
  // parseHeader has checked the record tables and their extents. Track
  // validated record ordinals directly, with no allocation per declaration.
  std::vector<bool> reached(database.scopeCount + database.objectCount);
  uint64_t reachedCount = 0;
  std::vector<uint64_t> pending{database.root};
  while (!pending.empty()) {
    uint64_t offset = pending.back();
    pending.pop_back();
    const uint8_t *record;
    uint32_t kind;
    if (!getRecord(database, offset, record, kind) ||
        kind == TALOS_RT_DESIGN_RECORD_TYPE)
      return false;
    uint64_t ordinal =
        kind == TALOS_RT_DESIGN_RECORD_SCOPE
            ? (offset - database.scopes) / kScopeSize
            : database.scopeCount + (offset - database.objects) / kObjectSize;
    if (reached[ordinal])
      return false;
    reached[ordinal] = true;
    ++reachedCount;
    uint32_t caps = read32(record + 4);
    uint32_t intrinsicKind = recordVPIKind(record);
    using VPIKind = talos::reflection::VPIObjectKind;
    if (intrinsicKind == uint32_t(VPIKind::ClockingIODecl) ||
        intrinsicKind == uint32_t(VPIKind::Attribute))
      return false; // These declarations have compact local names.
    bool internal = (caps & TALOS_RT_DESIGN_CAP_INTERNAL) != 0;
    bool isPropertyInstance = intrinsicKind == uint32_t(VPIKind::PropertyInst);
    propertyInstanceCount += isPropertyInstance;
    assertionOccurrenceCount +=
        isPropertyInstance ||
        intrinsicKind == uint32_t(VPIKind::PropertySpec) ||
        talos::reflection::isVPIAssertionFormal(intrinsicKind);
    bool lexicalAnchor = (caps & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0 &&
                         (kind == TALOS_RT_DESIGN_RECORD_PROCESS ||
                          kind == TALOS_RT_DESIGN_RECORD_FUNCTION ||
                          kind == TALOS_RT_DESIGN_RECORD_STORAGE ||
                          kind == TALOS_RT_DESIGN_RECORD_SCOPE ||
                          kind == TALOS_RT_DESIGN_RECORD_NET);
    bool explicitParameterRange =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        intrinsicKind == static_cast<uint32_t>(VPIKind::Parameter) &&
        (caps & TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) != 0;
    bool mayOmitIntrinsic =
        (kind == TALOS_RT_DESIGN_RECORD_SCOPE && offset == database.root) ||
        kind == TALOS_RT_DESIGN_RECORD_DRIVER ||
        (internal && (kind == TALOS_RT_DESIGN_RECORD_PROCESS ||
                      kind == TALOS_RT_DESIGN_RECORD_FUNCTION));
    if ((intrinsicKind == 0
             ? !mayOmitIntrinsic
             : internal || !recordKindSupportsVPI(kind, intrinsicKind)))
      return false;
    // An unstored variable shares its bit with a port, and is told apart from a
    // wrong record by having no access to its value.
    const bool unstoredVariable =
        kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
        (caps & (TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE |
                 TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE)) ==
            TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE;
    uint32_t supportedCaps =
        TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE |
        TALOS_RT_DESIGN_CAP_ITERATE | TALOS_RT_DESIGN_CAP_PORT_INPUT |
        TALOS_RT_DESIGN_CAP_PORT_OUTPUT | TALOS_RT_DESIGN_CAP_INTERNAL |
        TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE |
        TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC |
        TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR |
        TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK;
    if ((caps & ~supportedCaps) != 0 ||
        ((caps & TALOS_RT_DESIGN_CAP_WRITE) != 0 &&
         (database.profile & TALOS_RT_DESIGN_PROFILE_WRITE) == 0))
      return false;
    if ((caps & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) != 0 && !lexicalAnchor &&
        !explicitParameterRange && kind != TALOS_RT_DESIGN_RECORD_PORT) {
      const auto *descriptor =
          talos::reflection::findVPIObjectKind(intrinsicKind);
      if (kind != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT || !descriptor ||
          (descriptor->families &
           talos::reflection::vpiFamilyMask(
               talos::reflection::VPIObjectFamily::Typespec)) == 0)
        return false;
    }
    uint64_t stableID = read64(record + 8);
    if (!stableIDs[kind].insert(stableID).second)
      return false;
    std::string_view name;
    uint64_t nameOffset = read64(record + 40);
    bool unnamedTypespec =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        (caps & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) == 0 &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcreteTypespecObjects,
            intrinsicKind);
    bool sourceExpression = kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
                            isSourceExpressionKind(intrinsicKind);
    bool unnamedInheritance =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        (intrinsicKind == static_cast<uint32_t>(VPIKind::Extends) ||
         (intrinsicKind == static_cast<uint32_t>(VPIKind::ParamAssign) &&
          (caps & (TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT |
                   TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT))));
    bool primitiveTerminal =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        intrinsicKind == static_cast<uint32_t>(VPIKind::PrimTerm);
    bool primitive =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::PrimitiveConcreteObjects,
            intrinsicKind);
    bool unnamedAssertion =
        kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcurrentAssertionObjects,
            intrinsicKind);
    if (!getString(database, nameOffset, name) ||
        (sourceExpression || primitiveTerminal
             ? !name.empty()
             : name.empty() && !unnamedTypespec && !unnamedInheritance &&
                   !primitive && !unnamedAssertion &&
                   !(kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
                     (intrinsicKind == uint32_t(VPIKind::ClockingBlock) ||
                      intrinsicKind == uint32_t(VPIKind::UdpDefn)))))
      return false;
    if (kind == TALOS_RT_DESIGN_RECORD_SCOPE) {
      const bool generated = (caps & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0;
      if ((caps & ~TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) !=
              TALOS_RT_DESIGN_CAP_ITERATE ||
          (generated && (offset == database.root ||
                         (intrinsicKind != uint32_t(VPIKind::Module) &&
                          intrinsicKind != uint32_t(VPIKind::Interface) &&
                          intrinsicKind != uint32_t(VPIKind::Program)))) ||
          !validSource(database, read64(record + 48), read64(record + 56)))
        return false;
      hasGeneratedInstanceScopes |= generated;
      uint64_t parent = read64(record + 16);
      if (offset == database.root ? parent != 0
                                  : !isScopeOffset(database, parent))
        return false;
      uint64_t child = read64(record + 24);
      uint64_t childCount = 0;
      while (child != 0) {
        if (++childCount > database.scopeCount + database.objectCount)
          return false;
        const uint8_t *childRecord;
        uint32_t childKind;
        if (!getRecord(database, child, childRecord, childKind) ||
            childKind == TALOS_RT_DESIGN_RECORD_TYPE ||
            read64(childRecord + 16) != offset)
          return false;
        pending.push_back(child);
        child = nextOffset(childRecord, childKind);
      }
    } else {
      uint64_t typeOffset = read64(record + 48);
      if (!isScopeOffset(database, read64(record + 16)) ||
          !validSource(database, read64(record + 32), read64(record + 88)))
        return false;
      if (kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT) {
        if (intrinsicKind == uint32_t(VPIKind::ModPath) ||
            intrinsicKind == uint32_t(VPIKind::Tchk) ||
            intrinsicKind == uint32_t(VPIKind::TchkTerm) ||
            intrinsicKind == uint32_t(VPIKind::PathTerm) ||
            intrinsicKind == uint32_t(VPIKind::SpecParam))
          return false; // Specify inventories always use compact records.
        const auto *indexed =
            talos::reflection::findVPIIndexedAccess(intrinsicKind);
        bool relationIndexed =
            (caps & (TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY |
                     TALOS_RT_DESIGN_CAP_FRAME_LOCAL)) == 0 &&
            indexed &&
            indexed->accessKind ==
                talos::reflection::VPIIndexedAccessKind::RelationElement;
        using VPIKind = talos::reflection::VPIObjectKind;
        bool scalarPrimitive =
            intrinsicKind == static_cast<uint32_t>(VPIKind::Gate) ||
            intrinsicKind == static_cast<uint32_t>(VPIKind::Switch) ||
            intrinsicKind == static_cast<uint32_t>(VPIKind::Udp) ||
            intrinsicKind == static_cast<uint32_t>(VPIKind::UdpDefn);
        uint64_t actor = read64(record + 80);
        if (actor) {
          if (intrinsicKind != uint32_t(VPIKind::Gate) ||
              !(database.profile & TALOS_RT_DESIGN_PROFILE_WRITE) ||
              actor > database.objectCount)
            return false;
          const uint8_t *unit =
              database.data + database.objects + (actor - 1) * kObjectSize;
          if (recordKind(unit) != TALOS_RT_DESIGN_RECORD_PROCESS ||
              !(read32(unit + 4) & TALOS_RT_DESIGN_CAP_INTERNAL) ||
              read64(unit + 16) != read64(record + 16))
            return false;
          if (read64(unit + 72) !=
              (offset - database.objects) / kObjectSize + 1)
            return false;
          unprovenPrimitiveWrites.insert(offset);
        }
        if ((caps & ~(TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC |
                      TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY |
                      TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS |
                      TALOS_RT_DESIGN_CAP_FRAME_LOCAL |
                      lexicalInheritanceFlags | parameterSourceFlags)) != 0 ||
            !validParameterSourceFlags(intrinsicKind, caps) ||
            (typeOffset == 0
                 ? relationIndexed
                       ? intrinsicKind != static_cast<uint32_t>(
                                              talos::reflection::VPIObjectKind::
                                                  GenScopeArray) &&
                             read64(record + 56) == 0
                   : scalarPrimitive
                       ? read64(record + 56) > INT64_MAX ||
                             readI64(record + 64) !=
                                 (read64(record + 56) == 0
                                      ? 0
                                      : static_cast<int64_t>(
                                            read64(record + 56) - 1)) ||
                             readI64(record + 72) != 0
                       : read64(record + 56) != 0 || read64(record + 64) != 0 ||
                             read64(record + 72) != 0
                 : !isTypeOffset(database, typeOffset) ||
                       read64(record + 56) == 0 ||
                       read64(database.data + typeOffset + 8) !=
                           read64(record + 56)))
          return false;
      } else if (kind == TALOS_RT_DESIGN_RECORD_PROCESS ||
                 kind == TALOS_RT_DESIGN_RECORD_FUNCTION) {
        if ((caps & ~(TALOS_RT_DESIGN_CAP_INTERNAL |
                      TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR)) != 0 ||
            (internal && lexicalAnchor) || typeOffset != 0 ||
            read64(record + 56) != 0 || read64(record + 64) != 0 ||
            read64(record + 80) != 0)
          return false;
        if (uint64_t gate = read64(record + 72)) {
          if (!internal || kind != TALOS_RT_DESIGN_RECORD_PROCESS ||
              gate > database.objectCount)
            return false;
          const uint8_t *source =
              database.data + database.objects + (gate - 1) * kObjectSize;
          if (recordKind(source) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
              recordVPIKind(source) != uint32_t(VPIKind::Gate) ||
              read64(source + 80) !=
                  (offset - database.objects) / kObjectSize + 1)
            return false;
        }
      } else if (internal ||
                 ((caps & TALOS_RT_DESIGN_CAP_READ) == 0 &&
                  !unstoredVariable) ||
                 ((caps & TALOS_RT_DESIGN_CAP_EXPORT_WRITTEN) != 0 &&
                  ((kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
                    kind != TALOS_RT_DESIGN_RECORD_NET) ||
                   unstoredVariable)) ||
                 (caps &
                  ~(TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE |
                    TALOS_RT_DESIGN_CAP_EXPORT_WRITTEN |
                    TALOS_RT_DESIGN_CAP_PORT_INPUT |
                    TALOS_RT_DESIGN_CAP_PORT_OUTPUT |
                    TALOS_RT_DESIGN_CAP_PORT_REF |
                    TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE |
                    TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR |
                    TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK)) != 0 ||
                 !isTypeOffset(database, typeOffset) ||
                 read64(record + 56) == 0 ||
                 read64(database.data + typeOffset + 8) !=
                     read64(record + 56)) {
        return false;
      }
      uint32_t portCaps = caps & (TALOS_RT_DESIGN_CAP_PORT_INPUT |
                                  TALOS_RT_DESIGN_CAP_PORT_OUTPUT);
      uint32_t ordinalCaps = caps & TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK;
      bool wholePortSource =
          (caps & TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE) != 0;
      bool refPort = (caps & TALOS_RT_DESIGN_CAP_PORT_REF) != 0;
      if (wholePortSource && kind != TALOS_RT_DESIGN_RECORD_PORT &&
          !unstoredVariable)
        return false;
      if (kind == TALOS_RT_DESIGN_RECORD_PORT) {
        if (portCaps == 0 ||
            (refPort && portCaps != (TALOS_RT_DESIGN_CAP_PORT_INPUT |
                                     TALOS_RT_DESIGN_CAP_PORT_OUTPUT)) ||
            caps != (TALOS_RT_DESIGN_CAP_READ | portCaps | ordinalCaps |
                     (caps & TALOS_RT_DESIGN_CAP_PORT_REF) |
                     (caps & TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE)))
          return false;
      } else if (portCaps != 0 && kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
                 kind != TALOS_RT_DESIGN_RECORD_NET) {
        return false;
      } else if (portCaps == 0 &&
                 (ordinalCaps &
                  ~(kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT
                        ? parameterSourceFlags |
                              TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY |
                              TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS |
                              TALOS_RT_DESIGN_CAP_FRAME_LOCAL |
                              lexicalInheritanceFlags
                        : 0u)) != 0) {
        return false;
      }
      uint64_t stateOffset = read64(record + 80);
      uint64_t width = read64(record + 56);
      if (kind != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          (stateOffset > database.stateBitCount ||
           width > database.stateBitCount - stateOffset))
        return false;
    }
  }
  if (reachedCount != reached.size())
    return false;
  return true;
}

bool DatabaseValidator::checkFixedProperties() {
  // Fixed properties are a sparse, globally sorted map.  Validate against the
  // generated exact-kind catalog once when publishing the immutable image so
  // every VPI query can use a zero-allocation binary search.
  bool havePreviousFixedProperty = false;
  uint32_t previousFixedSource = 0;
  uint16_t previousFixedSelector = 0;
  bool fixedDefaultNetType = false;
  std::vector<bool> protectedStatements(database.statementCount, false);
  for (uint64_t index = 0; index != database.fixedPropertyCount; ++index) {
    const uint8_t *record =
        database.data + database.fixedProperties + index * kFixedPropertySize;
    uint32_t packedSource = read32(record);
    auto table = talos::reflection::unpackTableIndexKind(packedSource);
    uint32_t sourceIndex = talos::reflection::unpackTableIndex(packedSource);
    uint16_t selector = read16(record + 4);
    uint16_t kindAndFlags = read16(record + 6);
    uint64_t payload = read64(record + 8);
    if (talos::reflection::statementAssertionFlag(selector) ||
        selector == 603 || // vpiJoinType lives in the statement flags.
        (table == talos::reflection::TableKind::StaticObject &&
         talos::reflection::concurrentAssertionPropertyBits(selector).known))
      return false;
    if ((selector == 663 || selector == 664) &&
        (payload == 0 || payload > INT32_MAX))
      return false;
    if (selector == 663) {
      const uint8_t *next = record + kFixedPropertySize;
      if (index + 1 == database.fixedPropertyCount ||
          read32(next) != packedSource || read16(next + 4) != 664)
        return false;
    }
    if (!talos::reflection::isValidTableKind(table) ||
        (havePreviousFixedProperty &&
         std::tie(packedSource, selector) <=
             std::tie(previousFixedSource, previousFixedSelector)))
      return false;
    if (packedSource != previousFixedSource)
      fixedDefaultNetType = false;
    fixedDefaultNetType |= selector == 13; // vpiDefNetType
    havePreviousFixedProperty = true;
    previousFixedSource = packedSource;
    previousFixedSelector = selector;

    uint32_t exactKind = 0;
    switch (table) {
    case talos::reflection::TableKind::Scope:
      if (sourceIndex >= database.scopeCount)
        return false;
      exactKind = recordVPIKind(database.data + database.scopes +
                                uint64_t{sourceIndex} * kScopeSize);
      break;
    case talos::reflection::TableKind::Object:
      if (sourceIndex >= database.objectCount)
        return false;
      exactKind = recordVPIKind(database.data + database.objects +
                                uint64_t{sourceIndex} * kObjectSize);
      if (recordKind(database.data + database.objects +
                     uint64_t{sourceIndex} * kObjectSize) ==
              TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          (read32(database.data + database.objects +
                  uint64_t{sourceIndex} * kObjectSize + 4) &
           TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS) != 0) {
        // This typespec inherits the parameter's public kind, but is not a
        // parameter declaration. Only its exact source name is a fixed fact.
        if (selector != 2)
          return false;
        std::string_view name;
        if (!getString(database, payload, name) || name.empty())
          return false;
        namedUnresolvedAliases.insert(packedSource);
      }
      break;
    case talos::reflection::TableKind::Statement:
      if (sourceIndex >= database.statementCount)
        return false;
      exactKind = read16(database.data + database.statements +
                         uint64_t{sourceIndex} * kStatementSize + 36);
      break;
    case talos::reflection::TableKind::StaticObject:
      if (sourceIndex >= database.staticObjectCount)
        return false;
      exactKind = read16(database.data + database.staticObjects +
                         uint64_t{sourceIndex} * kStaticObjectSize + 28);
      break;
    }
    if (selector == 41 &&
        exactKind == uint32_t(talos::reflection::VPIObjectKind::EventStmt))
      return false;
    if (exactKind == uint32_t(talos::reflection::VPIObjectKind::ClockingIODecl) &&
        (selector == 2 || selector == 20))
      return false;
    if (exactKind == uint32_t(talos::reflection::VPIObjectKind::Attribute))
      return false; // The compact record contains all immutable properties.
    if ((exactKind == uint32_t(talos::reflection::VPIObjectKind::ModPath) &&
         talos::reflection::isModulePathProperty(selector)) ||
        (exactKind == uint32_t(talos::reflection::VPIObjectKind::PathTerm) &&
         talos::reflection::isPathTermProperty(selector)) ||
        (exactKind == uint32_t(talos::reflection::VPIObjectKind::Tchk) &&
         selector == 38) ||
        (exactKind == uint32_t(talos::reflection::VPIObjectKind::TchkTerm) &&
         selector == 36))
      return false;
    if (talos::reflection::isVPIClockingEdgeProperty(selector) &&
        (table == talos::reflection::TableKind::StaticObject ||
         !talos::reflection::isVPIClockingEdgeValue(payload)))
      return false;
    if (selector == 20 && talos::reflection::isVPIAssertionFormal(exactKind) &&
        (table == talos::reflection::TableKind::StaticObject ||
         !talos::reflection::isVPIAssertionFormalDirection(exactKind, payload)))
      return false;
    const auto *descriptor =
        talos::reflection::findVPIProperty(exactKind, selector);
    if (!descriptor ||
        (descriptor->realization !=
             talos::reflection::VPIPropertyRealization::FixedImage &&
         descriptor->realization !=
             talos::reflection::VPIPropertyRealization::DefinitionImage &&
         descriptor->realization !=
             talos::reflection::VPIPropertyRealization::OptionalImage) ||
        kindAndFlags != static_cast<uint16_t>(descriptor->valueKind))
      return false;
    if (table == talos::reflection::TableKind::Object && selector == 50 &&
        (read32(database.data + database.objects +
                uint64_t{sourceIndex} * kObjectSize + 4) &
         TALOS_RT_DESIGN_CAP_FRAME_LOCAL)) {
      if (payload != 1)
        return false;
      automaticFrameLocals.insert(packedSource);
    }
    using ValueKind = talos::reflection::VPIPropertyValueKind;
    switch (descriptor->valueKind) {
    case ValueKind::Boolean:
      // Optional source facts retain explicit false; ordinary FixedImage
      // Booleans keep their canonical false-as-absence encoding.
      if (payload > 1 ||
          (payload == 0 &&
           descriptor->realization !=
               talos::reflection::VPIPropertyRealization::OptionalImage))
        return false;
      break;
    case ValueKind::Integer:
      if (payload != static_cast<uint64_t>(
                         static_cast<int64_t>(static_cast<int32_t>(payload))))
        return false;
      if (talos::reflection::hasVPIIntegerPropertyDomain(selector) &&
          !talos::reflection::findVPIIntegerPropertyValue(
              selector, static_cast<uint32_t>(payload)))
        return false;
      break;
    case ValueKind::Int64:
      break;
    case ValueKind::String: {
      std::string_view value;
      if (!getString(database, payload, value) ||
          (payload != database.strings && database.data[payload - 1] != 0))
        return false;
      if (selector == 2 /* vpiName */)
        fixedNames.emplace(packedSource, value);
      break;
    }
    }
    if (exactKind == uint32_t(talos::reflection::VPIObjectKind::Function) &&
        selector == 4) {
      if (payload != 0)
        return false;
      voidFunctions.insert(packedSource);
    }
    if (selector == 602) { // vpiUnit
      using namespace talos::reflection;
      uint64_t offset = 0;
      if (exactKind != uint32_t(VPIObjectKind::Package) ||
          fixedDefaultNetType ||
          (table != TableKind::Object && table != TableKind::StaticObject) ||
          !packedObjectReferenceOffset(database, packedSource, offset) ||
          recordedScopeOffset(database, table, database.data + offset) !=
              database.root)
        return false;
      compilationUnits.try_emplace(packedSource, false);
    }
    if (selector == 33)
      primitiveTypes.emplace(packedSource, static_cast<uint32_t>(payload));
    if (exactKind ==
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::PrimTerm) &&
        selector == 20) {
      if (payload < 1 || payload > 3)
        return false;
      terminalDirections.emplace(packedSource, static_cast<uint32_t>(payload));
    }
    if (table == talos::reflection::TableKind::StaticObject &&
        exactKind == static_cast<uint32_t>(
                         talos::reflection::VPIObjectKind::Operation) &&
        selector == 39) {
      if (payload != 36)
        return false;
      foreachNullProperties.insert(packedSource);
    }
    if (table == talos::reflection::TableKind::Object &&
        recordKind(database.data + database.objects +
                   uint64_t{sourceIndex} * kObjectSize) ==
            TALOS_RT_DESIGN_RECORD_STATIC_OBJECT) {
      using Kind = talos::reflection::VPIObjectKind;
      if (exactKind == static_cast<uint32_t>(Kind::Operation) &&
          selector == 39) {
        if (payload == 67 || !talos::reflection::findVPISourceOperator(
                                 static_cast<uint32_t>(payload)))
          return false;
        sourceExpressionOperators.emplace(packedSource,
                                          static_cast<uint16_t>(payload));
      }
      if (exactKind == static_cast<uint32_t>(Kind::Constant) &&
          selector == 40) {
        if (payload != 7)
          return false;
        sourceExpressionConstants.insert(packedSource);
      }
    }
    if (exactKind == static_cast<uint32_t>(
                         talos::reflection::VPIObjectKind::Parameter) &&
        selector == 2) {
      std::string_view name;
      if (!getString(database, payload, name) || name.empty())
        return false;
      namedParameters.insert(packedSource);
    }
    if (selector == 74) {
      if (table == talos::reflection::TableKind::Statement)
        protectedStatements[sourceIndex] = true;
    } else if (selector == 11 || selector == 12) {
      // vpiTimeUnit and vpiTimePrecision are adjacent exact facts for a
      // package. A legacy image may omit both and inherit its physical scale.
      bool unit = selector == 11;
      int32_t exponent = static_cast<int32_t>(payload);
      if (exponent < -15 || exponent > 2 ||
          (unit ? index + 1 == database.fixedPropertyCount : index == 0))
        return false;
      const uint8_t *other =
          unit ? record + kFixedPropertySize : record - kFixedPropertySize;
      if (read32(other) != packedSource ||
          read16(other + 4) != (unit ? 12 : 11) ||
          (!unit && exponent > static_cast<int32_t>(read64(other + 8))))
        return false;
    } else if (selector == 15) {
      std::string_view file;
      if (!getString(database, payload, file) || file.empty())
        return false;
    } else if (selector == 16) {
      if (payload == 0 || payload > INT32_MAX)
        return false;
    }
  }
  for (uint32_t index = 0; index != database.statementCount; ++index) {
    bool protectedFlag = (read16(database.data + database.statements +
                                 uint64_t{index} * kStatementSize + 38) &
                          TALOS_RT_DESIGN_STATEMENT_PROTECTED) != 0;
    if (database.fixedProperties != 0 &&
        protectedFlag != protectedStatements[index])
      return false;
  }
  return true;
}

bool DatabaseValidator::checkResolvedNetTypes() {
  // Resolved net types are a canonical per-object run map. Gaps are
  // meaningful (the exact dominating subtype is unavailable), so adjacent
  // equal runs must be coalesced while unlike adjacent runs remain distinct.
  bool havePreviousResolvedRun = false;
  uint32_t previousResolvedObject = 0;
  uint32_t previousResolvedType = 0;
  uint64_t previousResolvedEnd = 0;
  for (uint64_t index = 0; index != database.resolvedNetRunCount; ++index) {
    const uint8_t *run =
        database.data + database.resolvedNetRuns + index * kResolvedNetRunSize;
    uint32_t objectIndex = read32(run);
    uint32_t netType = read32(run + 4);
    uint64_t firstBit = read64(run + 8);
    uint64_t bitCount = read64(run + 16);
    if (objectIndex >= database.objectCount || bitCount == 0)
      return false;
    const uint8_t *object =
        database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
    uint64_t width = read64(object + 56);
    uint32_t exactKind = recordVPIKind(object);
    const auto *descriptor = talos::reflection::findVPIProperty(exactKind, 61);
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_NET || !descriptor ||
        descriptor->realization !=
            talos::reflection::VPIPropertyRealization::IndexedImage ||
        firstBit > width || bitCount > width - firstBit ||
        !talos::reflection::findVPIIntegerPropertyValue(61, netType))
      return false;
    if (havePreviousResolvedRun) {
      if (objectIndex < previousResolvedObject ||
          (objectIndex == previousResolvedObject &&
           (firstBit < previousResolvedEnd ||
            (firstBit == previousResolvedEnd &&
             netType == previousResolvedType))))
        return false;
    }
    havePreviousResolvedRun = true;
    previousResolvedObject = objectIndex;
    previousResolvedType = netType;
    previousResolvedEnd = firstBit + bitCount;
  }
  return true;
}

bool DatabaseValidator::checkNetDelays() {
  // Net delays form a canonical sparse per-object run map. Gaps represent the
  // default zero delay. The third value may be -1 only for indefinite trireg
  // charge retention.
  bool havePreviousDelayRun = false;
  uint32_t previousDelayObject = 0;
  uint64_t previousDelayEnd = 0;
  std::array<int64_t, 3> previousDelays{};
  for (uint64_t index = 0; index != database.netDelayRunCount; ++index) {
    const uint8_t *run =
        database.data + database.netDelayRuns + index * kNetDelayRunSize;
    uint32_t objectIndex = read32(run);
    uint32_t reserved = read32(run + 4);
    uint64_t firstBit = read64(run + 8);
    uint64_t bitCount = read64(run + 16);
    std::array<int64_t, 3> delays{readI64(run + 24), readI64(run + 32),
                                  readI64(run + 40)};
    if (objectIndex >= database.objectCount || reserved != 0 || bitCount == 0 ||
        delays == std::array<int64_t, 3>{} || delays[0] < 0 || delays[1] < 0 ||
        delays[2] < -1)
      return false;
    const uint8_t *object =
        database.data + database.objects + uint64_t{objectIndex} * kObjectSize;
    uint64_t width = read64(object + 56);
    if (recordKind(object) != TALOS_RT_DESIGN_RECORD_NET || firstBit > width ||
        bitCount > width - firstBit)
      return false;
    if (havePreviousDelayRun &&
        (objectIndex < previousDelayObject ||
         (objectIndex == previousDelayObject &&
          (firstBit < previousDelayEnd ||
           (firstBit == previousDelayEnd && delays == previousDelays)))))
      return false;
    havePreviousDelayRun = true;
    previousDelayObject = objectIndex;
    previousDelayEnd = firstBit + bitCount;
    previousDelays = delays;
  }
  return true;
}

bool DatabaseValidator::checkTypes() {
  for (uint64_t index = 0; index != database.typeCount; ++index) {
    const uint8_t *record = database.data + database.types + index * kTypeSize;
    uint32_t encoded = read32(record + 4);
    uint32_t typeKind = encoded & UINT32_C(0xff);
    uint32_t flags = encoded >> 8;
    uint64_t width = read64(record + 8);
    uint64_t element = read64(record + 32);
    uint64_t firstChild = read64(record + 40);
    uint64_t childCount = read64(record + 48);
    uint64_t extent = 0;
    if (read32(record) != TALOS_RT_DESIGN_RECORD_TYPE ||
        typeKind < TALOS_RT_DESIGN_TYPE_SCALAR ||
        typeKind > TALOS_RT_DESIGN_TYPE_FIELD ||
        (flags &
         ~(TALOS_RT_DESIGN_TYPE_FOUR_STATE | TALOS_RT_DESIGN_TYPE_SIGNED |
           TALOS_RT_DESIGN_TYPE_PACKED | TALOS_RT_DESIGN_TYPE_TAGGED |
           TALOS_RT_DESIGN_TYPE_SOURCE_INTEGER |
           TALOS_RT_DESIGN_TYPE_SOURCE_TIME)) != 0 ||
        width == 0)
      return false;
    // Only a scalar has a source class, and at most one.
    const uint32_t sourceClass = flags & (TALOS_RT_DESIGN_TYPE_SOURCE_INTEGER |
                                          TALOS_RT_DESIGN_TYPE_SOURCE_TIME);
    if (sourceClass != 0 && (typeKind != TALOS_RT_DESIGN_TYPE_SCALAR ||
                             (sourceClass & (sourceClass - 1)) != 0))
      return false;
    bool hasElement = element != 0;
    bool hasChildren = firstChild != 0 || childCount != 0;
    if ((hasElement && !isTypeOffset(database, element)) ||
        (hasChildren &&
         (!isTypeOffset(database, firstChild) || childCount == 0 ||
          childCount > database.typeCount ||
          (childCount - 1) >
              (std::numeric_limits<uint64_t>::max() - firstChild) / kTypeSize ||
          !isTypeOffset(database, firstChild + (childCount - 1) * kTypeSize))))
      return false;
    switch (typeKind) {
    case TALOS_RT_DESIGN_TYPE_SCALAR:
      if (hasElement || hasChildren || read64(record + 56) != 0 ||
          read64(record + 64) != 0 ||
          (flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0 ||
          !rangeExtent(record, extent) || extent != width)
        return false;
      break;
    case TALOS_RT_DESIGN_TYPE_ARRAY:
      if (!hasElement || hasChildren || read64(record + 56) != 0 ||
          read64(record + 64) != 0 ||
          (flags &
           (TALOS_RT_DESIGN_TYPE_SIGNED | TALOS_RT_DESIGN_TYPE_TAGGED)) != 0 ||
          !rangeExtent(record, extent))
        return false;
      {
        const uint8_t *elementRecord = database.data + element;
        uint64_t elementWidth = read64(elementRecord + 8);
        uint32_t elementKind = read32(elementRecord + 4) & UINT32_C(0xff);
        uint32_t elementFlags = read32(elementRecord + 4) >> 8;
        if (elementKind == TALOS_RT_DESIGN_TYPE_FIELD || elementWidth == 0 ||
            extent == 0 || width % extent != 0 ||
            elementWidth > width / extent ||
            ((flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0 &&
             elementWidth != width / extent) ||
            ((flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0) !=
                ((elementFlags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0))
          return false;
      }
      break;
    case TALOS_RT_DESIGN_TYPE_STRUCT:
      if (hasElement || !hasChildren || read64(record + 56) != 0 ||
          read64(record + 64) != 0 ||
          (flags &
           (TALOS_RT_DESIGN_TYPE_SIGNED | TALOS_RT_DESIGN_TYPE_TAGGED)) != 0 ||
          !rangeExtent(record, extent) || extent != width)
        return false;
      break;
    case TALOS_RT_DESIGN_TYPE_UNION:
      if (hasElement || !hasChildren || read64(record + 64) != 0 ||
          (flags & TALOS_RT_DESIGN_TYPE_SIGNED) != 0 ||
          (((flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0) !=
           (read64(record + 56) != 0)) ||
          !rangeExtent(record, extent) || extent != width)
        return false;
      break;
    case TALOS_RT_DESIGN_TYPE_FIELD:
      if (!hasElement || hasChildren ||
          (flags & (TALOS_RT_DESIGN_TYPE_SIGNED | TALOS_RT_DESIGN_TYPE_PACKED |
                    TALOS_RT_DESIGN_TYPE_TAGGED)) != 0 ||
          !rangeExtent(record, extent) || extent != width)
        return false;
      {
        const uint8_t *elementRecord = database.data + element;
        uint32_t elementKind = read32(elementRecord + 4) & UINT32_C(0xff);
        uint32_t elementFlags = read32(elementRecord + 4) >> 8;
        if (elementKind == TALOS_RT_DESIGN_TYPE_FIELD ||
            read64(elementRecord + 8) != width ||
            ((flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0) !=
                ((elementFlags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0))
          return false;
      }
      break;
    }
    std::string_view name;
    if (!getString(database, read64(record + 72), name) || name.empty())
      return false;
  }

  for (uint64_t index = 0; index != database.typeCount; ++index) {
    const uint8_t *record = database.data + database.types + index * kTypeSize;
    uint32_t encoded = read32(record + 4);
    uint32_t kind = encoded & UINT32_C(0xff);
    if (kind != TALOS_RT_DESIGN_TYPE_STRUCT &&
        kind != TALOS_RT_DESIGN_TYPE_UNION)
      continue;
    uint32_t flags = encoded >> 8;
    uint64_t width = read64(record + 8);
    uint64_t firstChild = read64(record + 40);
    uint64_t childCount = read64(record + 48);
    const bool disjointTaggedUnion =
        kind == TALOS_RT_DESIGN_TYPE_UNION &&
        (flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0 &&
        (flags & TALOS_RT_DESIGN_TYPE_TAGGED) != 0;
    uint64_t sum = 0, maximum = 0;
    bool fourState = false;
    std::vector<std::pair<uint64_t, uint64_t>> packedRanges;
    packedRanges.reserve(static_cast<size_t>(childCount));
    for (uint64_t child = 0; child != childCount; ++child) {
      const uint8_t *field = database.data + firstChild + child * kTypeSize;
      uint64_t fieldWidth = read64(field + 8);
      uint64_t packedOffset = read64(field + 64);
      fourState |=
          ((read32(field + 4) >> 8) & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0;
      if (fieldWidth > UINT64_MAX - sum)
        return false;
      sum += fieldWidth;
      maximum = std::max(maximum, fieldWidth);
      if (kind == TALOS_RT_DESIGN_TYPE_STRUCT || disjointTaggedUnion ||
          (flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0) {
        uint64_t tagBits = read64(record + 56);
        if (kind == TALOS_RT_DESIGN_TYPE_UNION && tagBits > width)
          return false;
        uint64_t payloadWidth =
            kind == TALOS_RT_DESIGN_TYPE_UNION ? width - tagBits : width;
        if (packedOffset > payloadWidth ||
            fieldWidth > payloadWidth - packedOffset)
          return false;
        packedRanges.emplace_back(packedOffset, packedOffset + fieldWidth);
      } else if (packedOffset != 0) {
        return false;
      }
    }
    if (((flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0) != fourState)
      return false;
    if (kind == TALOS_RT_DESIGN_TYPE_STRUCT || disjointTaggedUnion) {
      // Unpacked storage may contain alignment and tail padding, notably
      // around string handles and real fields in covergroup options. Only
      // packed structs require contiguous bits (IEEE 1800-2023 7.2/7.2.1).
      bool packed = (flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
      if (packed && sum != width)
        return false;
      std::sort(packedRanges.begin(), packedRanges.end());
      uint64_t cursor = 0;
      for (auto [begin, end] : packedRanges) {
        if (begin < cursor || (packed && begin != cursor))
          return false;
        cursor = end;
      }
      if (packed && cursor != width)
        return false;
    } else {
      uint64_t tagBits = read64(record + 56);
      if (maximum > UINT64_MAX - tagBits || maximum + tagBits > width ||
          ((flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0 &&
           maximum + tagBits != width))
        return false;
    }
  }

  std::vector<uint8_t> typeState(static_cast<size_t>(database.typeCount));
  auto visitType = [&](uint64_t root) {
    struct WorkItem {
      uint64_t offset;
      bool finish;
    };
    std::vector<WorkItem> worklist{{root, false}};
    while (!worklist.empty()) {
      WorkItem item = worklist.back();
      worklist.pop_back();
      if (!isTypeOffset(database, item.offset))
        return false;
      size_t index =
          static_cast<size_t>((item.offset - database.types) / kTypeSize);
      if (item.finish) {
        typeState[index] = 2;
        continue;
      }
      if (typeState[index] == 1)
        return false;
      if (typeState[index] == 2)
        continue;
      typeState[index] = 1;
      worklist.push_back({item.offset, true});
      const uint8_t *record = database.data + item.offset;
      uint64_t firstChild = read64(record + 40);
      uint64_t childCount = read64(record + 48);
      for (uint64_t child = childCount; child != 0; --child) {
        uint64_t ordinal = child - 1;
        uint64_t childOffset = firstChild + ordinal * kTypeSize;
        const uint8_t *childRecord = database.data + childOffset;
        if ((read32(childRecord + 4) & UINT32_C(0xff)) !=
                TALOS_RT_DESIGN_TYPE_FIELD ||
            read64(childRecord + 56) != ordinal)
          return false;
        worklist.push_back({childOffset, false});
      }
      uint64_t element = read64(record + 32);
      if (element != 0)
        worklist.push_back({element, false});
    }
    return true;
  };
  for (uint64_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *record =
        database.data + database.objects + index * kObjectSize;
    uint32_t kind = recordKind(record);
    if (kind != TALOS_RT_DESIGN_RECORD_PROCESS &&
        kind != TALOS_RT_DESIGN_RECORD_FUNCTION &&
        !(kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          read64(record + 48) == 0) &&
        !visitType(read64(record + 48)))
      return false;
  }
  for (uint64_t index = 0; index != database.mailboxElementBindingCount;
       ++index) {
    talos::reflection::MailboxElementBindingView binding(
        database.data + database.mailboxElementBindings +
        index * kMailboxElementBindingSize);
    if (binding.getPhysicalTypeIndex() >= database.typeCount ||
        !visitType(database.types +
                   uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize))
      return false;
  }
  for (uint64_t index = 0; index != database.boxTypeBindingCount; ++index) {
    talos::reflection::BoxTypeBindingView binding(
        database.data + database.boxTypeBindings + index * kBoxTypeBindingSize);
    if (binding.getPhysicalTypeIndex() >= database.typeCount ||
        !visitType(database.types +
                   uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize))
      return false;
  }
  for (uint64_t index = 0; index != database.valueElementBindingCount;
       ++index) {
    talos::reflection::ValueElementBindingView binding(
        database.data + database.valueElementBindings +
        index * kValueElementBindingSize);
    if (binding.getPhysicalTypeIndex() >= database.typeCount ||
        !visitType(database.types +
                   uint64_t{binding.getPhysicalTypeIndex()} * kTypeSize))
      return false;
  }
  if (std::any_of(typeState.begin(), typeState.end(),
                  [](uint8_t state) { return state != 2; }))
    return false;
  return true;
}

bool DatabaseValidator::checkSemanticTypes() {
  auto getRelativeStringAllowEmpty = [&](uint32_t relative,
                                         std::string_view &result) {
    return relative != 0 && relative < database.stringSize &&
           getString(database, database.strings + relative, result);
  };

  uint32_t previousSemanticRootSource = 0;
  std::vector<bool> objectSemanticRoots(database.objectCount, false);
  staticObjectSemanticRoots =
      std::vector<bool>(database.staticObjectCount, false);
  for (uint64_t index = 0; index != database.semanticRootBindingCount;
       ++index) {
    const uint8_t *binding = database.data + database.semanticRootBindings +
                             index * kSemanticRootBindingSize;
    const uint32_t packedSource = read32(binding);
    const uint32_t semanticType = read32(binding + 4);
    uint64_t sourceOffset = 0;
    if (packedSource == UINT32_MAX ||
        (index != 0 && packedSource <= previousSemanticRootSource) ||
        !packedObjectReferenceOffset(database, packedSource, sourceOffset) ||
        semanticType >= database.semanticTypeCount)
      return false;
    previousSemanticRootSource = packedSource;
    const auto table = talos::reflection::unpackTableIndexKind(packedSource);
    const uint32_t sourceIndex =
        talos::reflection::unpackTableIndex(packedSource);
    if (table == talos::reflection::TableKind::Object)
      objectSemanticRoots[sourceIndex] = true;
    else
      staticObjectSemanticRoots[sourceIndex] = true;
  }

  const uint32_t semanticFlagMask =
      TALOS_RT_DESIGN_SEMANTIC_SIGNED | TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE |
      TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE | TALOS_RT_DESIGN_SEMANTIC_TAGGED |
      TALOS_RT_DESIGN_SEMANTIC_SOFT | TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX |
      TALOS_RT_DESIGN_SEMANTIC_PROJECTED;
  std::vector<uint8_t> semanticState(database.semanticTypeCount, 0);
  for (uint32_t index = 0; index != database.semanticTypeCount; ++index) {
    const uint8_t *type = database.data + database.semanticTypes +
                          uint64_t{index} * kSemanticTypeSize;
    uint32_t encoded = read32(type);
    uint32_t kind = encoded & UINT32_C(0xff);
    uint32_t flags = encoded & semanticFlagMask;
    uint32_t publicVPIKind =
        (encoded & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
        TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
    uint32_t firstEdge = read32(type + 4);
    uint32_t edgeCount = read32(type + 8);
    uint32_t aliasObject = read32(type + 12);
    uint32_t identityTarget = read32(type + 16);
    uint32_t name = read32(type + 20);
    uint32_t modport = read32(type + 24);
    uint32_t queueBound = read32(type + 28);
    int64_t rangeLeft = readI64(type + 32);
    int64_t rangeRight = readI64(type + 40);
    uint64_t bitWidth = read64(type + 48);
    uint64_t tagBits = read64(type + 56);
    std::string_view semanticText;
    bool ranged = kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                  kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
                  ((kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
                    kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
                    kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
                   rangeLeft != rangeRight);
    bool aggregate = kind >= TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT &&
                     kind <= TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION;
    const auto *publicKind =
        talos::reflection::findVPIObjectKind(publicVPIKind);
    bool internalUntypedShape =
        publicVPIKind == 0 && (kind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED ||
                               kind == TALOS_RT_DESIGN_SEMANTIC_COVERGROUP ||
                               kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                               kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY);
    if (kind > TALOS_RT_DESIGN_SEMANTIC_PROPERTY ||
        (!internalUntypedShape &&
         (!publicKind ||
          publicKind->role != talos::reflection::VPIObjectRole::Concrete ||
          (publicKind->families &
           talos::reflection::vpiFamilyMask(
               talos::reflection::VPIObjectFamily::Typespec)) == 0)) ||
        (encoded & ~(UINT32_C(0xff) | semanticFlagMask |
                     TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK)) != 0 ||
        ((flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0) != ranged ||
        firstEdge > database.semanticTypeEdgeCount ||
        edgeCount > database.semanticTypeEdgeCount - firstEdge ||
        (name != 0 && !getRelativeString(name, semanticText)) ||
        (modport != 0 && !getRelativeStringAllowEmpty(modport, semanticText)))
      return false;
    if (identityTarget != UINT32_MAX) {
      uint64_t targetOffset = 0;
      if (!packedObjectReferenceOffset(database, identityTarget,
                                       targetOffset) ||
          (kind != TALOS_RT_DESIGN_SEMANTIC_CLASS &&
           kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
           kind != TALOS_RT_DESIGN_SEMANTIC_ENUM))
        return false;
      uint32_t expectedTarget =
          kind == TALOS_RT_DESIGN_SEMANTIC_CLASS
              ? static_cast<uint32_t>(
                    talos::reflection::VPIObjectKind::ClassDefn)
          : kind == TALOS_RT_DESIGN_SEMANTIC_ENUM
              ? static_cast<uint32_t>(
                    talos::reflection::VPIObjectKind::EnumTypespec)
              : static_cast<uint32_t>(
                    talos::reflection::VPIObjectKind::InterfaceTypespec);
      if (objectReferenceVPIKind(database, targetOffset) != expectedTarget)
        return false;
      if (kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
        uint32_t targetRoot = UINT32_MAX;
        if (!findSemanticRootBinding(database, identityTarget, targetRoot) ||
            targetRoot >= database.semanticTypeCount)
          return false;
        const uint8_t *canonical = database.data + database.semanticTypes +
                                   uint64_t{targetRoot} * kSemanticTypeSize;
        uint32_t canonicalEncoded = read32(canonical);
        if ((canonicalEncoded & UINT32_C(0xff)) != kind ||
            (canonicalEncoded &
             TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) !=
                (encoded & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) ||
            read32(canonical + 12) != UINT32_MAX ||
            read32(canonical + 16) != identityTarget ||
            read32(canonical + 20) != name || read32(canonical + 24) != modport)
          return false;
      } else if (kind == TALOS_RT_DESIGN_SEMANTIC_ENUM) {
        uint32_t targetRoot;
        if (aliasObject != UINT32_MAX || edgeCount != 1 ||
            !findSemanticRootBinding(database, identityTarget, targetRoot) ||
            targetRoot >= database.semanticTypeCount)
          return false;
        const uint8_t *canonical = database.data + database.semanticTypes +
                                   uint64_t{targetRoot} * kSemanticTypeSize;
        uint32_t canonicalEdge = read32(canonical + 4);
        if (read32(canonical) != encoded || read32(canonical + 8) != 1 ||
            read32(canonical + 16) != UINT32_MAX ||
            read32(canonical + 20) != name ||
            canonicalEdge >= database.semanticTypeEdgeCount ||
            read32(database.data + database.semanticTypeEdges +
                   uint64_t{firstEdge} * kSemanticTypeEdgeSize) !=
                read32(database.data + database.semanticTypeEdges +
                       uint64_t{canonicalEdge} * kSemanticTypeEdgeSize))
          return false;
      }
    } else if (kind == TALOS_RT_DESIGN_SEMANTIC_CLASS ||
               kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
      return false;
    }
    if ((modport != 0) != (kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE))
      return false;
    bool tagged = (flags & TALOS_RT_DESIGN_SEMANTIC_TAGGED) != 0;
    bool soft = (flags & TALOS_RT_DESIGN_SEMANTIC_SOFT) != 0;
    bool isSigned = (flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
    bool isFourState = (flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
    if ((flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) && !isFourState)
      return false;
    bool packedAggregate = kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
                           kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
    bool unionType = kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
                     kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION;
    // IEEE 1800-2023 7.3.1 and A.2.2.1 (union [ soft | tagged ]): soft
    // qualifies only an untagged packed union.
    if ((tagged && !unionType) ||
        (soft && (kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION || tagged)) ||
        (!tagged && tagBits != 0) || (packedAggregate && bitWidth == 0) ||
        // IEEE 1800-2023 7.3.2 specifies a tag's size and position only for
        // the packed representation; an unpacked tagged union's tag is
        // physical storage, so its semantic record carries no tag bits.
        (aggregate && !packedAggregate &&
         (bitWidth != 0 || tagBits != 0 || isSigned || soft)) ||
        (!aggregate && (tagged || soft || bitWidth != 0 || tagBits != 0)) ||
        (kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE && queueBound != 0))
      return false;
    if ((flags & TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX) != 0 &&
        kind != TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
      return false;
    if (aliasObject != UINT32_MAX) {
      uint64_t aliasOffset = 0;
      if (!packedObjectReferenceOffset(database, aliasObject, aliasOffset))
        return false;
      const uint8_t *alias = database.data + aliasOffset;
      const auto *aliasKind = talos::reflection::findVPIObjectKind(
          objectReferenceVPIKind(database, aliasOffset));
      bool namedTypespec =
          isStaticObjectOffset(database, aliasOffset)
              ? read32(alias + 16) != 0
              : recordKind(alias) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
                    (read32(alias + 4) & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) !=
                        0;
      if (!namedTypespec ||
          objectReferenceVPIKind(database, aliasOffset) != publicVPIKind ||
          !aliasKind ||
          (aliasKind->families &
           talos::reflection::vpiFamilyMask(
               talos::reflection::VPIObjectFamily::Typespec)) == 0)
        return false;
    }
    uint32_t expectedEdges = 0;
    switch (kind) {
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_QUEUE:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_MAILBOX:
      expectedEdges = 1;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY:
      expectedEdges = 2;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION:
      if (edgeCount == 0)
        return false;
      expectedEdges = edgeCount;
      break;
    default:
      break;
    }
    if (edgeCount != expectedEdges)
      return false;
    bool childFourState = false;
    for (uint32_t ordinal = 0; ordinal != edgeCount; ++ordinal) {
      const uint8_t *edge =
          database.data + database.semanticTypeEdges +
          uint64_t{firstEdge + ordinal} * kSemanticTypeEdgeSize;
      uint32_t child = read32(edge);
      uint32_t roleAndFlags = read32(edge + 4);
      uint32_t role = roleAndFlags & UINT32_C(0xff);
      uint32_t edgeFlags = roleAndFlags >> 8;
      uint32_t edgeOrdinal = read32(edge + 8);
      uint32_t edgeName = read32(edge + 12);
      uint32_t expectedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT;
      if (kind == TALOS_RT_DESIGN_SEMANTIC_ENUM)
        expectedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE;
      else if (kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY && ordinal == 0)
        expectedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX;
      else if (aggregate)
        expectedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER;
      std::string_view text;
      if (child >= database.semanticTypeCount || role != expectedRole ||
          (aggregate
               ? edgeFlags < TALOS_RT_DESIGN_SEMANTIC_EDGE_NOT_RANDOM ||
                     edgeFlags > TALOS_RT_DESIGN_SEMANTIC_EDGE_RANDOM_CYCLIC
               : edgeFlags != 0) ||
          edgeOrdinal != ordinal ||
          (aggregate ? !getRelativeString(edgeName, text) : edgeName != 0) ||
          (!aggregate && read64(edge + 16) != 0))
        return false;
      uint32_t childKind = read32(database.data + database.semanticTypes +
                                  uint64_t{child} * kSemanticTypeSize) &
                           UINT32_C(0xff);
      uint32_t childFlags = read32(database.data + database.semanticTypes +
                                   uint64_t{child} * kSemanticTypeSize) &
                            semanticFlagMask;
      childFourState |= (childFlags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0;
      if (kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY && ordinal == 0 &&
          (((flags & TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX) != 0) !=
           (childKind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED)))
        return false;
      if (kind == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
          ((flags ^ childFlags) & (TALOS_RT_DESIGN_SEMANTIC_SIGNED |
                                   TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE)) != 0)
        return false;
      if ((kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
           kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) &&
          (((flags ^ childFlags) & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 ||
           (kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY
                ? ((flags ^ childFlags) & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0
                : isSigned)))
        return false;
    }
    if (aggregate && childFourState != isFourState)
      return false;
    switch (kind) {
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
      if (isFourState)
        return false;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
    case TALOS_RT_DESIGN_SEMANTIC_REG:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
      if (!isFourState)
        return false;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
      if (isSigned || !isFourState)
        return false;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_UNKNOWN:
    case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
      break;
    default:
      if (!aggregate && kind != TALOS_RT_DESIGN_SEMANTIC_ENUM &&
          kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
          kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
          (isSigned || isFourState))
        return false;
      break;
    }
  }
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    const auto *kind =
        talos::reflection::findVPIObjectKind(recordVPIKind(object));
    bool typespec =
        kind && (kind->families &
                 talos::reflection::vpiFamilyMask(
                     talos::reflection::VPIObjectFamily::Typespec)) != 0;
    uint32_t caps = recordKind(object) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT
                        ? read32(object + 4)
                        : 0;
    bool unresolved =
        (caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER) != 0;
    bool unresolvedAlias =
        (caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS) != 0;
    bool lexicalClass = caps & TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC;
    if (typespec && ((unresolved || unresolvedAlias || lexicalClass)
                         ? objectSemanticRoots[index]
                         : !objectSemanticRoots[index]))
      return false;
    uint32_t packed =
        (static_cast<uint32_t>(talos::reflection::TableKind::Object) << 30) |
        index;
    if (unresolvedAlias) {
      if (recordVPIKind(object) !=
              static_cast<uint32_t>(
                  talos::reflection::VPIObjectKind::TypeParameter) ||
          caps != (TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS |
                   TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) ||
          read64(object + 48) != 0 || objectSemanticRoots[index] ||
          !namedUnresolvedAliases.count(packed))
        return false;
      unresolvedTypeAliases.insert(packed);
    }
    if ((caps & TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY) != 0) {
      using Kind = talos::reflection::VPIObjectKind;
      if (caps != TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY ||
          !objectSemanticRoots[index] || read64(object + 48) != 0 ||
          (!talos::reflection::vpiObjectSetContains(
               talos::reflection::VPIObjectSetID::DataVariableObjects,
               recordVPIKind(object)) &&
           recordVPIKind(object) != static_cast<uint32_t>(Kind::NamedEvent) &&
           recordVPIKind(object) !=
               static_cast<uint32_t>(Kind::NamedEventArray)))
        return false;
      sourceClassProperties.insert(packed);
    }
    if ((caps & TALOS_RT_DESIGN_CAP_FRAME_LOCAL) != 0) {
      const auto *automatics = talos::reflection::findVPITraversal(
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::Frame),
          static_cast<uint32_t>(
              talos::reflection::VPIRelationKind::AutomaticsRel),
          talos::reflection::VPITraversalMode::Iterate);
      if (caps != TALOS_RT_DESIGN_CAP_FRAME_LOCAL ||
          !objectSemanticRoots[index] ||
          !isTypeOffset(database, read64(object + 48)) || !automatics ||
          !talos::reflection::vpiObjectSetContains(automatics->targets,
                                                   recordVPIKind(object)))
        return false;
      if (talos::reflection::findVPIProperty(recordVPIKind(object), 50) &&
          !automaticFrameLocals.count(packed))
        return false;
      frameLocals.insert(packed);
    }
    if (unresolved)
      unresolvedTypeParameters.insert(packed);
    if ((caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER) != 0) {
      if (objectSemanticRoots[index])
        return false;
      unresolvedValueParameters.insert(packed);
    }
    if (recordVPIKind(object) ==
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::PrimTerm)) {
      if (recordKind(object) != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT || caps ||
          objectSemanticRoots[index] || read64(object + 48) ||
          read64(object + 56) || read64(object + 64) || read64(object + 72) ||
          read64(object + 80) || !terminalDirections.count(packed))
        return false;
      primitiveTerminals.insert(packed);
    }
    if (recordKind(object) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        isSourceExpressionKind(recordVPIKind(object))) {
      bool constant =
          recordVPIKind(object) ==
          static_cast<uint32_t>(talos::reflection::VPIObjectKind::Constant);
      if (constant != objectSemanticRoots[index] || read32(object + 4) != 0 ||
          (constant && sourceExpressionConstants.count(packed) == 0) ||
          (recordVPIKind(object) ==
               static_cast<uint32_t>(
                   talos::reflection::VPIObjectKind::Operation) &&
           sourceExpressionOperators.count(packed) == 0))
        return false;
      sourceExpressionObjects.insert(packed);
    }
    if ((caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT) != 0)
      unavailableParameterDefaults.insert(packed);
  }
  for (uint32_t index = 0; index != database.staticObjectCount; ++index) {
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{index} * kStaticObjectSize;
    const auto *kind =
        talos::reflection::findVPIObjectKind(read16(object + 28));
    bool typespec =
        kind && (kind->families &
                 talos::reflection::vpiFamilyMask(
                     talos::reflection::VPIObjectFamily::Typespec)) != 0;
    uint32_t caps = compactStaticCapabilities(object);
    bool unresolved =
        (caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER) != 0;
    if ((caps & (TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY |
                 TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS |
                 TALOS_RT_DESIGN_CAP_FRAME_LOCAL | lexicalInheritanceFlags)) !=
            0 ||
        !validParameterSourceFlags(read16(object + 28), caps) ||
        (typespec && (unresolved ? staticObjectSemanticRoots[index]
                                 : !staticObjectSemanticRoots[index])))
      return false;
    uint32_t packed =
        (static_cast<uint32_t>(talos::reflection::TableKind::StaticObject)
         << 30) |
        index;
    if (unresolved)
      unresolvedTypeParameters.insert(packed);
    if ((caps & TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER) != 0) {
      if (staticObjectSemanticRoots[index])
        return false;
      unresolvedValueParameters.insert(packed);
    }
    if (read16(object + 28) ==
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::PrimTerm)) {
      if (caps || staticObjectSemanticRoots[index] || read32(object + 16) ||
          !terminalDirections.count(packed))
        return false;
      primitiveTerminals.insert(packed);
    }
    // Compact operation records are only skipped foreach dimensions. Their
    // unique source owner and absence of outgoing operands are proved below.
    bool foreachNull =
        read16(object + 28) ==
        static_cast<uint32_t>(talos::reflection::VPIObjectKind::Operation);
    if (foreachNull) {
      if (caps || staticObjectSemanticRoots[index] || read32(object + 16) ||
          !foreachNullProperties.count(packed))
        return false;
      foreachNulls.insert(packed);
    }
    if ((!foreachNull && isSourceExpressionKind(read16(object + 28))) ||
        talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::TaskFunctionCallObjects,
            read16(object + 28)))
      return false;
    if ((caps & TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT) != 0)
      unavailableParameterDefaults.insert(packed);
  }
  auto expectedPublicKind = [](uint32_t kind, uint32_t flags,
                               uint32_t elementKind) -> uint32_t {
    using VPIKind = talos::reflection::VPIObjectKind;
    switch (kind) {
    case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
      return static_cast<uint32_t>(
          (flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0
              ? VPIKind::LogicTypespec
              : VPIKind::BitTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
      return static_cast<uint32_t>(VPIKind::BitTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
    case TALOS_RT_DESIGN_SEMANTIC_REG:
      return static_cast<uint32_t>(VPIKind::LogicTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
      return static_cast<uint32_t>(VPIKind::ByteTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
      return static_cast<uint32_t>(VPIKind::ShortIntTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_INT:
      return static_cast<uint32_t>(VPIKind::IntTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
      return static_cast<uint32_t>(VPIKind::LongIntTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
      return static_cast<uint32_t>(VPIKind::IntegerTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
      return static_cast<uint32_t>(VPIKind::EnumTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
      return static_cast<uint32_t>(VPIKind::TimeTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
      return static_cast<uint32_t>(VPIKind::ShortRealTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      return static_cast<uint32_t>(VPIKind::RealTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_STRING:
      return static_cast<uint32_t>(VPIKind::StringTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_CHANDLE:
      return static_cast<uint32_t>(VPIKind::ChandleTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY:
      return elementKind == static_cast<uint32_t>(VPIKind::EnumTypespec) ||
                     elementKind ==
                         static_cast<uint32_t>(VPIKind::StructTypespec) ||
                     elementKind ==
                         static_cast<uint32_t>(VPIKind::UnionTypespec) ||
                     elementKind ==
                         static_cast<uint32_t>(VPIKind::PackedArrayTypespec)
                 ? static_cast<uint32_t>(VPIKind::PackedArrayTypespec)
                 : elementKind;
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_QUEUE:
    case TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY:
      return static_cast<uint32_t>(VPIKind::ArrayTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT:
      return static_cast<uint32_t>(VPIKind::StructTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
    case TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION:
      return static_cast<uint32_t>(VPIKind::UnionTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_CLASS:
    case TALOS_RT_DESIGN_SEMANTIC_PROCESS:
    case TALOS_RT_DESIGN_SEMANTIC_MAILBOX:
    case TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE:
      return static_cast<uint32_t>(VPIKind::ClassTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE:
      return static_cast<uint32_t>(VPIKind::InterfaceTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_EVENT:
      return static_cast<uint32_t>(VPIKind::EventTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_VOID:
      return static_cast<uint32_t>(VPIKind::VoidTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_SEQUENCE:
      return static_cast<uint32_t>(VPIKind::SequenceTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_PROPERTY:
      return static_cast<uint32_t>(VPIKind::PropertyTypespec);
    case TALOS_RT_DESIGN_SEMANTIC_UNTYPED:
      return 0;
    default:
      return 0;
    }
  };
  std::vector<SemanticWorkItem> semanticWorklist;
  for (uint32_t root = 0; root != database.semanticTypeCount; ++root) {
    if (semanticState[root] == 2)
      continue;
    semanticWorklist.push_back({root, false});
    while (!semanticWorklist.empty()) {
      SemanticWorkItem item = semanticWorklist.back();
      semanticWorklist.pop_back();
      if (item.finish) {
        const uint8_t *type = database.data + database.semanticTypes +
                              uint64_t{item.index} * kSemanticTypeSize;
        uint32_t encoded = read32(type);
        uint32_t kind = encoded & UINT32_C(0xff);
        uint32_t flags = encoded & semanticFlagMask;
        uint32_t elementKind = 0;
        if (kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY) {
          uint32_t firstEdge = read32(type + 4);
          const uint8_t *edge = database.data + database.semanticTypeEdges +
                                uint64_t{firstEdge} * kSemanticTypeEdgeSize;
          const uint8_t *element = database.data + database.semanticTypes +
                                   uint64_t{read32(edge)} * kSemanticTypeSize;
          elementKind = (read32(element) &
                         TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
                        TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
        }
        uint32_t actual =
            (encoded & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
            TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
        if (actual != expectedPublicKind(kind, flags, elementKind))
          return false;
        semanticState[item.index] = 2;
        continue;
      }
      if (semanticState[item.index] == 1)
        return false;
      if (semanticState[item.index] == 2)
        continue;
      semanticState[item.index] = 1;
      semanticWorklist.push_back({item.index, true});
      const uint8_t *type = database.data + database.semanticTypes +
                            uint64_t{item.index} * kSemanticTypeSize;
      uint32_t firstEdge = read32(type + 4);
      uint32_t edgeCount = read32(type + 8);
      for (uint32_t ordinal = edgeCount; ordinal != 0; --ordinal) {
        const uint8_t *edge =
            database.data + database.semanticTypeEdges +
            uint64_t{firstEdge + ordinal - 1} * kSemanticTypeEdgeSize;
        semanticWorklist.push_back({read32(edge), false});
      }
    }
  }
  return true;
}

bool DatabaseValidator::checkParameterRanges() {
  // A claimed directly declared parameter range must resolve to the exact
  // packed-array semantic root whose endpoints answer vpiLeftRange and
  // vpiRightRange. Validate the compact and promoted full-record forms here,
  // after the root-binding and semantic graphs are known to be well formed.
  auto hasValidExplicitParameterRange = [&](talos::reflection::TableKind table,
                                            uint32_t index) {
    uint32_t packedSource = 0;
    uint32_t semanticRoot = 0;
    if (!talos::reflection::tryPackTableIndex(table, index, packedSource) ||
        !findSemanticRootBinding(database, packedSource, semanticRoot))
      return false;
    const uint8_t *semantic = database.data + database.semanticTypes +
                              uint64_t{semanticRoot} * kSemanticTypeSize;
    uint32_t encoded = read32(semantic);
    return (encoded & UINT32_C(0xff)) ==
               TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
           (encoded & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
  };
  for (uint32_t index = 0; index != database.objectCount; ++index) {
    const uint8_t *object =
        database.data + database.objects + uint64_t{index} * kObjectSize;
    if (recordKind(object) == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
        recordVPIKind(object) ==
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::Parameter) &&
        (read32(object + 4) & TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) !=
            0 &&
        !hasValidExplicitParameterRange(talos::reflection::TableKind::Object,
                                        index))
      return false;
  }
  for (uint32_t index = 0; index != database.staticObjectCount; ++index) {
    const uint8_t *object = database.data + database.staticObjects +
                            uint64_t{index} * kStaticObjectSize;
    if ((read16(object + 30) & TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) !=
            0 &&
        !hasValidExplicitParameterRange(
            talos::reflection::TableKind::StaticObject, index))
      return false;
  }

  for (uint32_t index = 0; index != database.semanticRootBindingCount;
       ++index) {
    const uint8_t *binding = database.data + database.semanticRootBindings +
                             uint64_t{index} * kSemanticRootBindingSize;
    uint64_t objectOffset = 0;
    if (!packedObjectReferenceOffset(database, read32(binding), objectOffset))
      return false;
    uint32_t root = read32(binding + 4);
    bool assertionLocal = isStaticObjectOffset(database, objectOffset) &&
                          (read16(database.data + objectOffset + 30) &
                           TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL);
    if (sourceClassProperties.count(read32(binding)) != 0 ||
        frameLocals.count(read32(binding)) != 0 || assertionLocal) {
      // Reuse the generated typespec-to-variable mapping. Events are separate
      // declaration kinds, including an unpacked event-array declaration.
      const uint8_t *semantic = database.data + database.semanticTypes +
                                uint64_t{root} * kSemanticTypeSize;
      uint32_t rootKind =
          (read32(semantic) & TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
          TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
      uint32_t expected = 0;
      if (const auto *mapping = talos::reflection::findVPIIndexedTypeResult(
              talos::reflection::VPIIndexedAccessKind::VariableElement,
              rootKind))
        expected = mapping->resultType;
      bool eventArray = false;
      while ((read32(semantic) & UINT32_C(0xff)) ==
             TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
        eventArray = true;
        const uint8_t *edge =
            database.data + database.semanticTypeEdges +
            uint64_t{read32(semantic + 4)} * kSemanticTypeEdgeSize;
        semantic = database.data + database.semanticTypes +
                   uint64_t{read32(edge)} * kSemanticTypeSize;
      }
      if ((read32(semantic) & UINT32_C(0xff)) == TALOS_RT_DESIGN_SEMANTIC_EVENT)
        expected = static_cast<uint32_t>(
            eventArray ? talos::reflection::VPIObjectKind::NamedEventArray
                       : talos::reflection::VPIObjectKind::NamedEvent);
      // A covergroup has no typespec to derive its variable from (37.25).
      if (!eventArray && (read32(semantic) & UINT32_C(0xff)) ==
                             TALOS_RT_DESIGN_SEMANTIC_COVERGROUP)
        expected =
            static_cast<uint32_t>(talos::reflection::VPIObjectKind::ClassVar);
      if (!expected ||
          expected != objectReferenceVPIKind(database, objectOffset))
        return false;
    }
    // A type parameter is itself a typespec while unresolved (37.25), but
    // its elaborated semantic root describes its effective type (37.28).
    // Only concrete typespec declarations share their root's exact kind.
    if (!talos::reflection::vpiObjectSetContains(
            talos::reflection::VPIObjectSetID::ConcreteTypespecObjects,
            objectReferenceVPIKind(database, objectOffset)))
      continue;
    uint32_t rootKind = (read32(database.data + database.semanticTypes +
                                uint64_t{root} * kSemanticTypeSize) &
                         TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK) >>
                        TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
    if (rootKind != objectReferenceVPIKind(database, objectOffset))
      return false;
  }
  return true;
}

bool DatabaseValidator::checkClassTypes() {
  // Runtime classes and builtins have canonical typespec identities. Only
  // user classes need a runtime class-ID binding; builtins bind their exact
  // semantic specialization directly. Aliases retain their lexical spelling.
  uint64_t previousClassID = 0;
  for (uint64_t index = 0; index != database.classTypeBindingCount; ++index) {
    talos::reflection::ClassTypeBindingView binding(
        database.data + database.classTypeBindings +
        index * kClassTypeBindingSize);
    uint64_t classID = binding.getClassID();
    uint32_t packed = binding.getTypespecIndexAndTable();
    uint64_t targetOffset = 0;
    uint32_t root = UINT32_MAX;
    if (classID == 0 || (index && classID <= previousClassID) ||
        !packedObjectReferenceOffset(database, packed, targetOffset) ||
        objectReferenceVPIKind(database, targetOffset) !=
            static_cast<uint32_t>(
                talos::reflection::VPIObjectKind::ClassTypespec) ||
        !findSemanticRootBinding(database, packed, root) ||
        root >= database.semanticTypeCount ||
        !canonicalClassRoots.emplace(packed, root).second)
      return false;
    const uint8_t *type = database.data + database.semanticTypes +
                          uint64_t{root} * kSemanticTypeSize;
    if ((read32(type) & UINT32_C(0xff)) != TALOS_RT_DESIGN_SEMANTIC_CLASS ||
        read32(type + 12) != UINT32_MAX)
      return false;
    previousClassID = classID;
    canonicalClassTypes.emplace(classID, packed);
  }
  uint32_t previousClassSemantic = 0;
  for (uint64_t index = 0; index != database.semanticClassBindingCount;
       ++index) {
    talos::reflection::SemanticClassBindingView binding(
        database.data + database.semanticClassBindings +
        index * kSemanticClassBindingSize);
    uint32_t semantic = binding.getSemanticType();
    uint32_t packedTarget = binding.getTypespecIndexAndTable();
    if (semantic >= database.semanticTypeCount ||
        (index && semantic <= previousClassSemantic))
      return false;
    auto target = canonicalClassRoots.find(packedTarget);
    if (target == canonicalClassRoots.end()) {
      uint64_t targetOffset = 0;
      uint32_t root = UINT32_MAX;
      if (!packedObjectReferenceOffset(database, packedTarget, targetOffset) ||
          objectReferenceVPIKind(database, targetOffset) !=
              static_cast<uint32_t>(
                  talos::reflection::VPIObjectKind::ClassTypespec) ||
          !findSemanticRootBinding(database, packedTarget, root) ||
          root >= database.semanticTypeCount ||
          !isBuiltinClassKind(read32(semanticRecord(root)) & UINT32_C(0xff)) ||
          read32(semanticRecord(root) + 12) != UINT32_MAX)
        return false;
      target = canonicalClassRoots.emplace(packedTarget, root).first;
    }
    const uint8_t *type = semanticRecord(semantic);
    const uint8_t *canonical = semanticRecord(target->second);
    uint32_t kind = read32(type) & UINT32_C(0xff);
    if (kind != (read32(canonical) & UINT32_C(0xff)) ||
        (!isBuiltinClassKind(kind) &&
         (kind != TALOS_RT_DESIGN_SEMANTIC_CLASS ||
          read32(type + 16) != read32(canonical + 16))))
      return false;
    if (semantic == target->second)
      canonicalClassRootBindings.insert(packedTarget);
    semanticClassTargets.emplace(semantic, packedTarget);
    previousClassSemantic = semantic;
  }
  return true;
}

bool DatabaseValidator::checkNormalizedTypes() {
  // Normalize the already validated DAG structurally, ignoring typedef
  // spelling. A class child uses its canonical specialization, since generic
  // siblings can share a lexical ClassDefn. Interned keys make repeated
  // subgraphs and duplicate canonical builtin types exact, without recursion.
  std::vector<uint32_t> normalizedTypes;
  std::map<std::vector<uint64_t>, uint32_t> normalizedTypeKeys;
  std::unordered_map<std::string_view, uint64_t> normalizedNames;
  auto normalizeName = [&](uint32_t relative) -> uint64_t {
    if (relative == 0)
      return 0;
    // checkSemanticTypes has validated each spelling. A virtual interface
    // without a modport (25.9) has a present but empty modport string.
    std::string_view name;
    if (relative >= database.stringSize ||
        !getString(database, database.strings + relative, name))
      return UINT64_MAX;
    return normalizedNames.emplace(name, normalizedNames.size() + 1)
        .first->second;
  };
  auto normalizeType = [&](uint32_t root) {
    if (normalizedTypes.empty())
      normalizedTypes.resize(database.semanticTypeCount, 0);
    std::vector<SemanticWorkItem> work{{root, false}};
    while (!work.empty()) {
      auto [index, finish] = work.back();
      work.pop_back();
      if (normalizedTypes[index])
        continue;
      const uint8_t *type = semanticRecord(index);
      uint32_t firstEdge = read32(type + 4), count = read32(type + 8);
      if (!finish) {
        work.push_back({index, true});
        for (uint32_t ordinal = count; ordinal != 0; --ordinal) {
          const uint8_t *edge =
              database.data + database.semanticTypeEdges +
              uint64_t{firstEdge + ordinal - 1} * kSemanticTypeEdgeSize;
          work.push_back({read32(edge), false});
        }
        continue;
      }
      uint32_t classTarget = UINT32_MAX;
      if ((read32(type) & UINT32_C(0xff)) == TALOS_RT_DESIGN_SEMANTIC_CLASS) {
        auto binding = semanticClassTargets.find(index);
        if (binding == semanticClassTargets.end())
          return false;
        classTarget = binding->second;
      }
      uint64_t name = normalizeName(read32(type + 20));
      uint64_t modport = normalizeName(read32(type + 24));
      if (name == UINT64_MAX || modport == UINT64_MAX)
        return false;
      std::vector<uint64_t> key{read32(type),
                                read32(type + 16),
                                classTarget,
                                name,
                                modport,
                                read32(type + 28),
                                read64(type + 32),
                                read64(type + 40),
                                read64(type + 48),
                                read64(type + 56),
                                count};
      for (uint32_t ordinal = 0; ordinal != count; ++ordinal) {
        const uint8_t *edge =
            database.data + database.semanticTypeEdges +
            uint64_t{firstEdge + ordinal} * kSemanticTypeEdgeSize;
        uint64_t edgeName = normalizeName(read32(edge + 12));
        if (edgeName == UINT64_MAX)
          return false;
        key.insert(key.end(), {normalizedTypes[read32(edge)], read32(edge + 4),
                               read32(edge + 8), edgeName, read64(edge + 16)});
      }
      normalizedTypes[index] =
          normalizedTypeKeys
              .emplace(std::move(key), normalizedTypeKeys.size() + 1)
              .first->second;
    }
    return true;
  };
  std::unordered_map<uint32_t, uint32_t> canonicalBuiltinTypes;
  std::unordered_set<uint32_t> canonicalBuiltinChildren;
  for (const auto &[target, root] : canonicalClassRoots) {
    if (!isBuiltinClassKind(read32(semanticRecord(root)) & UINT32_C(0xff)))
      continue;
    canonicalBuiltinObjects.insert(target);
    std::vector<uint32_t> work{root};
    while (!work.empty()) {
      uint32_t index = work.back();
      work.pop_back();
      if (!canonicalBuiltinChildren.insert(index).second)
        continue;
      const uint8_t *type = semanticRecord(index);
      if (read32(type + 12) != UINT32_MAX)
        return false;
      for (uint32_t ordinal = 0; ordinal != read32(type + 8); ++ordinal) {
        const uint8_t *edge =
            database.data + database.semanticTypeEdges +
            uint64_t{read32(type + 4) + ordinal} * kSemanticTypeEdgeSize;
        work.push_back(read32(edge));
      }
    }
    if (!normalizeType(root) ||
        !canonicalBuiltinTypes.emplace(normalizedTypes[root], target).second)
      return false;
  }
  for (const auto &[semantic, target] : semanticClassTargets) {
    if (isBuiltinClassKind(read32(semanticRecord(semantic)) & UINT32_C(0xff)) &&
        (!normalizeType(semantic) ||
         normalizedTypes[semantic] !=
             normalizedTypes[canonicalClassRoots.at(target)]))
      return false;
  }
  for (const auto &[semantic, target] : semanticClassTargets) {
    const uint8_t *type = database.data + database.semanticTypes +
                          uint64_t{semantic} * kSemanticTypeSize;
    uint32_t alias = read32(type + 12);
    if (alias == UINT32_MAX)
      continue;
    uint32_t aliasRoot = UINT32_MAX;
    if (!findSemanticRootBinding(database, alias, aliasRoot))
      return false;
    auto binding = semanticClassTargets.find(aliasRoot);
    if (binding == semanticClassTargets.end() || binding->second != target)
      return false;
  }
  if (canonicalClassRootBindings.size() != canonicalClassRoots.size())
    return false;
  return true;
}

bool design::validateDatabaseImpl(const Database &database) {
  return DatabaseValidator(database).run();
}
