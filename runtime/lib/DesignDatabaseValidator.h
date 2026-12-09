//===- DesignDatabaseValidator.h - Database validator -----------*- C++ -*-===//
//
// DatabaseValidator validates a database image once, when it loads; its
// sections are defined in DesignDatabaseValidation.cpp,
// DesignDatabaseBindings.cpp and DesignDatabaseRelations.cpp. This header
// also declares what only the load-time validation files share: the
// cross-table validators, the expression checks and the traversal range.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_DESIGNDATABASEVALIDATOR_H
#define TALOS_RUNTIME_LIB_DESIGNDATABASEVALIDATOR_H

#include "DesignDatabaseShared.h"

namespace talos::runtime::design {

inline bool validRange(uint64_t offset, uint64_t count, uint64_t stride,
                       uint64_t size) {
  if (count != 0 && stride > std::numeric_limits<uint64_t>::max() / count)
    return false;
  uint64_t bytes = count * stride;
  return offset <= size && bytes <= size - offset;
}

inline bool sequenceFormalAllowsDefault(const Database &database,
                                        uint64_t offset) {
  using namespace talos::reflection;
  return isStaticObjectOffset(database, offset) &&
         vpiAssertionFormalAllowsDefault(decodeAssertionFormalDirection(
             read16(database.data + offset + 30)));
}

uint64_t declarationFormalCount(const Database &database, uint32_t packedDecl,
                                uint16_t formal);

std::optional<uint64_t> propertyFormalCount(const Database &database,
                                            uint32_t packedCall);

bool validateClassCallDispatch(const Database &database);

uint32_t initializerSourceScope(const Database &database, uint32_t source);

bool validateInitializers(const Database &database);

bool validateCodeUnitScopes(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames);

bool validateInterfaceCallDispatch(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames);

bool validateLexicalInheritance(
    const Database &database,
    const std::unordered_map<uint32_t, std::string_view> &fixedNames);

inline uint32_t expressionFloatingKind(const Database &database,
                                       uint32_t semantic) {
  if (semantic >= database.semanticTypeCount)
    return 0;
  uint32_t kind = read32(database.data + database.semanticTypes +
                         uint64_t{semantic} * kSemanticTypeSize) &
                  ~TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_MASK;
  return kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
                 kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME
             ? kind
             : 0;
}

bool validClockingDelayLiteral(const VPIFrozenValue &value);

bool validateExpressions(
    const Database &database, std::vector<uint8_t> &frozenReferenced,
    std::unordered_set<uint32_t> &unclaimedMatchCalls,
    const std::unordered_set<uint32_t> &operandCalls,
    std::vector<std::pair<uint64_t, uint64_t>> &assertionLexicalUses,
    std::vector<std::pair<uint64_t, uint32_t>> &lexicalCallScopes,
    std::vector<std::pair<uint32_t, uint32_t>> &letFormalProofs,
    const std::vector<std::pair<uint32_t, uint32_t>> &attributeTargets,
    std::unordered_map<uint32_t, uint64_t> &specifyTermSignals,
    std::unordered_map<uint32_t, unsigned> &primitiveDelayArities);

// The generated traversal catalog is sorted by source kind. Restrict
// relationship validation to that kind's contiguous rows.
inline auto traversalRange(uint32_t kind) {
  using namespace talos::reflection;
  auto end = std::end(vpiTraversals);
  auto first =
      std::lower_bound(std::begin(vpiTraversals), end, kind,
                       [](const VPITraversalDescriptor &edge, uint32_t value) {
                         return edge.sourceType < value;
                       });
  auto last = std::upper_bound(
      first, end, kind, [](uint32_t value, const VPITraversalDescriptor &edge) {
        return value < edge.sourceType;
      });
  return std::make_pair(first, last);
}

// Validates a database image once, when it loads: run() checks every table and
// the cross-table invariants that queries rely on.
class DatabaseValidator {
public:
  explicit DatabaseValidator(const Database &database) : database(database) {}
  bool run();

private:
  // The sections of run(), in order.

  // The root scope and the coverage scope bindings.
  bool checkRootAndCoverage();
  // The scope tree: every scope and object record, reached once from the root.
  bool checkScopeTree();
  // Fixed properties, against the generated exact-kind catalog.
  bool checkFixedProperties();
  // The resolved net type runs.
  bool checkResolvedNetTypes();
  // The net delay runs.
  bool checkNetDelays();
  // The type table, its acyclic graph, and the types that objects and element
  // bindings reference.
  bool checkTypes();
  // Semantic root bindings, semantic type records, the objects that use them
  // and the semantic graph.
  bool checkSemanticTypes();
  // Explicitly declared parameter ranges.
  bool checkParameterRanges();
  // Class type and semantic class bindings.
  bool checkClassTypes();
  // Canonical class roots and builtins, by structural normalization.
  bool checkNormalizedTypes();
  // Frame local bindings.
  bool checkFrameLocals();
  // Value layouts.
  bool checkValueLayouts();
  // Event and modport bindings.
  bool checkEventsAndModports();
  // Event array storage bindings.
  bool checkEventArrays();
  // Class member bindings.
  bool checkClassMembers();
  // Variables with lexical owners, and the variable kinds of class members.
  bool checkLexicalVariables();
  // The frozen value pool and its bindings.
  bool checkFrozenValues();
  // The statement table.
  bool checkStatements();
  // Thread origin and call site bindings.
  bool checkCallSites();
  // Static call ownership and the statement parent chains.
  bool checkStatementParents();
  // The static object table.
  bool checkStaticObjects();
  // Definitions, their specializations and parameter values.
  bool checkDefinitions();
  // Expression attributes and the expressions.
  bool checkExpressions();
  // Definition bindings.
  bool checkDefinitionBindings();
  // Definition member instance relations and their inverse.
  bool checkMemberInstances();
  // Statement sites.
  bool checkStatementSites();
  // The relation table.
  bool checkRelations();
  // The proofs that the relation table and earlier sections collected: owners,
  // imports, timing checks and paths, lexical uses, parameters, variables,
  // locals and terminals.
  bool checkRelationProofs();
  // Terminal driver bindings.
  bool checkTerminalDrivers();
  // Unresolved type aliases.
  bool checkUnresolvedAliases();
  // Expression trees and references, class member and modport parents,
  // statement containment and primitive delay arities.
  bool checkExpressionTrees();
  // The relation index.
  bool checkRelationIndex();
  // The name index.
  bool checkNameIndex();
  // Every static object is reachable by name or by relation.
  bool checkStaticReachability();
  // Typedef owners, enum constant inventories and whole-source ports.
  bool checkEnumsAndPorts();

  // Checks and lookups that several sections use.
  static bool validParameterSourceFlags(uint32_t kind, uint32_t caps);
  static bool isSourceExpressionKind(uint32_t kind);
  bool getRelativeString(uint32_t relative, std::string_view &result) const;
  const uint8_t *semanticRecord(uint32_t index) const;
  static bool isBuiltinClassKind(uint32_t kind);
  static uint32_t relationEndpoint(talos::reflection::TableKind table,
                                   uint32_t index);
  static uint64_t lexicalPair(uint32_t parent, uint32_t child);
  bool validPrimitiveDelayArity(uint32_t owner, uint32_t kind,
                                unsigned arity) const;

  const Database &database;

  // Object sets, maps and counts that several sections fill and check.
  static constexpr uint32_t parameterSourceFlags =
      TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER |
      TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER |
      TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT;
  std::unordered_set<uint64_t> unprovenPrimitiveWrites;
  std::unordered_set<uint32_t> sourceClassProperties;
  std::unordered_set<uint32_t> frameLocals, automaticFrameLocals;
  std::unordered_map<uint32_t, uint32_t> frameLocalOwners;
  std::unordered_set<uint32_t> frameLocalForward, frameLocalReverse;
  std::unordered_map<uint32_t, std::string_view> fixedNames;
  std::unordered_map<uint32_t, uint32_t> sourceClassPropertyOwners;
  std::unordered_map<uint32_t, uint32_t> sourceClassPropertyScopes;
  std::unordered_set<uint32_t> unresolvedTypeParameters;
  std::unordered_set<uint32_t> unresolvedTypeAliases, namedUnresolvedAliases;
  std::unordered_map<uint32_t, uint32_t> unresolvedAliasOwners,
      unresolvedAliasScopes, unresolvedAliasTargets;
  std::unordered_set<uint32_t> unresolvedValueParameters;
  std::unordered_set<uint32_t> primitiveTerminals;
  std::unordered_map<uint32_t, uint32_t> terminalDirections, primitiveTypes;
  std::unordered_map<uint32_t, uint32_t> terminalOwners, terminalPrimitives;
  std::unordered_set<uint32_t> foreachNulls, foreachNullProperties;
  std::unordered_set<uint32_t> sourceExpressionObjects;
  std::unordered_map<uint32_t, uint16_t> sourceExpressionOperators;
  std::unordered_set<uint32_t> sourceExpressionConstants;
  std::unordered_set<uint32_t> namedParameters;
  std::unordered_set<uint32_t> unavailableParameterDefaults;
  uint64_t assertionOccurrenceCount = 0, propertyInstanceCount = 0;
  bool hasGeneratedInstanceScopes = false;

  // Function returns and compilation units, from the fixed properties.
  std::unordered_set<uint32_t> voidFunctions;
  std::unordered_map<uint32_t, uint32_t> functionReturns;
  std::unordered_map<uint32_t, bool> compilationUnits;

  // Static objects with a semantic root binding, and the semantic walks' work
  // item.
  std::vector<bool> staticObjectSemanticRoots;
  struct SemanticWorkItem {
    uint32_t index;
    bool finish;
  };

  // Canonical class types and their semantic bindings.
  std::unordered_map<uint32_t, uint32_t> canonicalClassRoots;
  std::unordered_map<uint64_t, uint32_t> canonicalClassTypes;
  std::unordered_set<uint32_t> canonicalClassRootBindings;
  std::unordered_map<uint32_t, uint32_t> semanticClassTargets;

  // Canonical builtin type objects.
  std::unordered_set<uint32_t> canonicalBuiltinObjects;

  // Frame local names by owner.
  std::unordered_map<uint32_t, std::unordered_set<std::string_view>> localNames;

  // Bound events and modport parents.
  std::unordered_set<uint32_t> boundEvents;
  std::unordered_set<uint64_t> modportParents;

  // Event array storage.
  std::unordered_map<uint32_t, uint64_t> eventArrayStorage;
  std::unordered_set<uint64_t> eventBackingStorage;

  // Bound class fields, their storage and parents.
  std::unordered_set<uint32_t> boundClassFields;
  std::unordered_set<uint64_t> classBackingStorage;
  std::unordered_set<uint64_t> classMemberParents;

  // Lexical variable storage, owners and scopes.
  std::unordered_set<uint32_t> lexicalVariableStorage;
  std::unordered_map<uint32_t, uint32_t> lexicalVariableOwners,
      lexicalVariableScopes;

  // Referenced frozen values and frozen enum constants.
  std::vector<uint8_t> frozenValueReferenced;
  std::unordered_set<uint32_t> frozenEnumConstants;

  // Statement parent states and site masks.
  std::vector<uint8_t> parentState;
  std::vector<uint8_t> siteMasks;

  // Call objects, match-item and operand calls, call owners and scopes.
  std::unordered_set<uint32_t> callObjects;
  std::unordered_set<uint32_t> unclaimedMatchCalls;
  std::unordered_set<uint32_t> operandCalls;
  std::unordered_map<uint32_t, uint32_t> callOwners;
  std::unordered_set<uint32_t> callScopes;

  // Clocking IO and attribute counts, paths, timing checks and specparams.
  uint32_t clockingIOCount = 0;
  uint32_t attributeCount = 0;
  struct PathProof {
    bool inventory = false, instance = false, module = false;
    uint32_t inputs = 0, outputs = 0, data = 0, edge = UINT32_MAX;
  };
  struct PathTermProof {
    uint32_t owner = UINT32_MAX, reverse = UINT32_MAX;
    uint64_t net = 0;
  };
  std::unordered_map<uint32_t, PathProof> modulePaths;
  std::unordered_map<uint32_t, PathTermProof> pathTerms;
  struct TimingCheckProof {
    uint32_t reference = UINT32_MAX;
    uint32_t data = UINT32_MAX;
    bool inventory = false;
    bool module = false;
  };
  struct TimingTermProof {
    uint64_t signal = 0;
    uint32_t check = UINT32_MAX;
    uint32_t reverse = UINT32_MAX;
  };
  std::unordered_map<uint32_t, TimingCheckProof> timingChecks;
  std::unordered_map<uint32_t, TimingTermProof> timingTerms;
  std::unordered_map<uint32_t, uint8_t> specparams;

  // Bound definitions, shared member inventories, the parameter value count.
  std::vector<bool> boundDefinitions;
  std::unordered_set<uint64_t> sharedMemberInventories;
  uint32_t nextParameterValue = 0;

  // Uses and proofs from the expressions, checked against the relations.
  std::vector<std::pair<uint64_t, uint64_t>> assertionLexicalUses;
  std::vector<std::pair<uint64_t, uint32_t>> lexicalCallScopes;
  std::unordered_map<uint32_t, uint64_t> specifyTermSignals;
  std::vector<std::pair<uint32_t, uint32_t>> letFormalProofs;
  std::unordered_map<uint32_t, unsigned> primitiveDelayArities;

  // Inverse port connection keys.
  std::unordered_set<uint64_t> inverseConnectionKeys;

  // Proofs from the relation table, checked after it.
  struct IncomingRelation {
    uint8_t modeMask = 0;
    uint8_t sourceTable = 0;
    uint32_t sourceIndex = 0;
    uint16_t sourceKind = 0;
    uint16_t selector = 0;
    uint32_t ordinal = 0;
  };
  std::vector<IncomingRelation> incomingRelations;
  bool haveStatementContainment = false;
  struct PackageAssertionOwner {
    std::optional<uint32_t> inventory;
    std::optional<uint32_t> reverse;
  };
  std::unordered_map<uint32_t, PackageAssertionOwner> packageAssertionOwners;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> letFormalOwners;
  std::unordered_map<uint64_t, uint64_t> assertionLexicalParents;
  std::unordered_map<uint64_t, uint32_t> assertionDeclarationScopes;
  std::unordered_set<uint64_t> staticLexicalChildren;
  // Marked net records can have a lexical owner (true) or, for an
  // interconnect declared directly in an instance, its scope owner (false).
  std::unordered_map<uint32_t, bool> lexicalNetDeclarations;
  struct PackageNetOwner {
    uint32_t inventory = UINT32_MAX;
    uint32_t reverse = UINT32_MAX;
    uint8_t selectors = 0;
    bool interconnect = false;
  };
  std::unordered_map<uint32_t, PackageNetOwner> packageNetOwners;
  struct PackageNettypeOwner {
    uint32_t inventory = UINT32_MAX;
    uint32_t reverse = UINT32_MAX;
  };
  std::unordered_map<uint32_t, PackageNettypeOwner> packageNettypeOwners;
  // The two low bits record the typed inventory and internal-scope edges.
  // Array members use the same proof slot once their index entry is checked.
  static constexpr uint8_t instanceInventory = 1, internalScope = 2;
  static constexpr uint8_t instanceProof = instanceInventory | internalScope;
  std::vector<uint64_t> generatedInstanceProofs;
  std::vector<bool> generatedInstanceArrays;
  std::unordered_set<uint64_t> staticLexicalParents;
  std::unordered_set<uint64_t> canonicalMethodObjects;
  std::unordered_set<uint64_t> statementTypedefObjects;
  std::unordered_set<uint64_t> multipleTypedefOwners;
  std::unordered_map<uint32_t, uint32_t> frozenEnumOwners;
  std::unordered_map<uint32_t, std::vector<uint32_t>> frozenEnumInventories;
  std::unordered_map<uint32_t, uint32_t> enumAliasTargets;
  std::unordered_set<uint32_t> importTargets, importedEnumConstants;
  std::unordered_map<uint32_t, std::unordered_set<uint32_t>>
      namedPackageImports;
  std::unordered_map<uint32_t, uint64_t> unresolvedParameterParents;
  std::unordered_map<uint32_t, uint32_t> foreachNullOwners;
  std::unordered_map<uint32_t, uint32_t> foreachCollections, foreachSlotCounts;
  std::unordered_map<uint32_t, uint32_t> expressionParents;
  std::unordered_map<uint32_t, uint32_t> expressionOperandCounts;
  std::unordered_map<uint32_t, uint32_t> attributeOwners;
  std::unordered_set<uint32_t> explicitClassAssignments;
  std::unordered_map<uint32_t, uint32_t> actualScopes, lexicalClassScopes;
  std::vector<std::pair<uint32_t, uint32_t>> expressionReferences;
  std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>>
      parameterPositions;
  std::vector<uint32_t> firstStaticSuccessor;
  std::vector<uint32_t> staticSuccessorCount;
  std::vector<uint32_t> staticSuccessors;
  std::vector<bool> reachableStatic;

  // Names and objects that the name index covers.
  std::vector<bool> indexedObjects;
  std::unordered_map<uint64_t, uint64_t> indexedNames;
};

} // namespace talos::runtime::design

#endif // TALOS_RUNTIME_LIB_DESIGNDATABASEVALIDATOR_H
