//===- DesignDatabaseSerializer.h - Database serializer ---------*- C++ -*-===//
//
// The state of serializing one design's reflection database and the phases
// that build its image. DesignDatabaseSerialization.cpp holds run(), which
// calls the phases in order, and the helpers all phases use; the phases live
// in the DesignDatabaseSerialization*.cpp files.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_DESIGNDATABASESERIALIZER_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_DESIGNDATABASESERIALIZER_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace talos::bytecode {

// The database profile bit of write access, and the flags and limits the
// phases pack into image fields.
constexpr uint32_t kDatabaseProfileWrite = TALOS_RT_DESIGN_PROFILE_WRITE;
constexpr uint32_t kDefinitionMemberRefObjectFlag = UINT32_C(1) << 31;
constexpr uint32_t kDefinitionMemberInstanceTargetFlag = UINT32_C(1) << 31;
constexpr uint32_t kVirtualBindingLimit = UINT32_C(1) << 30;

// Defined in DesignDatabaseSerialization.cpp and shared by the
// DesignDatabaseSerialization*.cpp files.

/// Whether `index` lies in the declared range [left:right], which may count
/// down; if so, `ordinal` is its distance from `left` and `extent` the range's
/// size.
bool declaredIndexOrdinal(int64_t left, int64_t right, int64_t index,
                          uint64_t &ordinal, uint64_t &extent);

/// Serializes one design's reflection database: run() calls the phases in
/// order. The members are serializeDesignDatabase's parameters and the state
/// the phases share.
class DesignDatabaseSerializer {
public:
  DesignDatabaseSerializer(
      sim::SimDesignOp design, uint32_t profile, bool includeStatements,
      const llvm::DenseMap<uint64_t, uint64_t> &storageOffsets,
      const llvm::DenseMap<uint64_t, uint64_t> &netOffsets,
      const llvm::DenseMap<uint64_t, uint64_t> &driverOffsets,
      const llvm::DenseSet<uint64_t> &exportWrittenStorage = {},
      const llvm::DenseSet<uint64_t> &exportWrittenNets = {})
      : design(design), profile(profile), includeStatements(includeStatements),
        storageOffsets(storageOffsets), netOffsets(netOffsets),
        driverOffsets(driverOffsets),
        exportWrittenStorage(exportWrittenStorage),
        exportWrittenNets(exportWrittenNets) {}

  /// The database image, or an empty image on failure.
  llvm::SmallVector<uint8_t> run();

private:
  // The phases of run(), in the order it calls them.

  /// Collects the design's declaration operations by kind and by symbol, with
  /// the port sources and connections.
  mlir::LogicalResult collectDeclarations();
  /// Builds the scope, object, static object and statement records, with their
  /// static inventory IDs and forwarded waveform sources.
  mlir::LogicalResult collectRecords();
  /// Adds the call and local records, resolves display paths and static lookup
  /// names, sorts the record tables and checks the scope tree.
  mlir::LogicalResult finalizeObjectTable();
  /// Indexes the records by ID and by declaration, and builds the definition
  /// tables and the thread origin bindings.
  mlir::LogicalResult indexRecordsAndDefinitions();
  /// Resolves the image object references of anchors, types, class members and
  /// aliases, and builds the call-site, frame-local, code-unit, event and
  /// terminal driver bindings.
  mlir::LogicalResult resolveObjectRefs();
  /// Builds the storage, net and port references and the definition member
  /// instance relations.
  mlir::LogicalResult bindDefinitionMembers();
  /// Adds the automatic relations of ports, the physical child chain and
  /// statement scopes.
  mlir::LogicalResult addAutomaticRelations();
  /// Adds the relations of automatic and static procedural variables in source
  /// order.
  mlir::LogicalResult orderProceduralVariables();
  /// Adds the lexical ownership, typespec, enum, modport and class inheritance
  /// relations.
  mlir::LogicalResult addLexicalAndTypeRelations();
  /// Binds class members, class call dispatch and interface callables.
  mlir::LogicalResult bindClassMembersAndDispatch();
  /// Adds the statement, initializer, call-site and foreach relations.
  mlir::LogicalResult addStatementRelations();
  /// Adds the design's general relations, sorts the relation table and builds
  /// the relation index.
  mlir::LogicalResult resolveGeneralRelations();
  /// Interns the physical type of every object.
  mlir::LogicalResult internPhysicalTypes();
  /// Interns the semantic types of anchors, typespecs and objects, and the
  /// class type bindings.
  mlir::LogicalResult internSemanticTypes();
  /// Builds the value element and box type bindings that pair source semantics
  /// with storage.
  mlir::LogicalResult buildValueLayouts();
  /// Freezes immutable object values and builds the expression tables.
  mlir::LogicalResult freezeValuesAndBuildExpressions();
  /// Collects the fixed properties and the resolved-net and net-delay runs.
  mlir::LogicalResult collectFixedProperties();
  /// Interns the strings and lays out the image's tables.
  mlir::LogicalResult planImageLayout();
  /// Writes the scope, object, static object, type, statement, statement site
  /// and relation tables.
  mlir::LogicalResult writeObjectTables();
  /// Writes the semantic directory with the coverage scopes, the semantic type
  /// and interface tables, and the binding tables.
  void writeSemanticAndBindingTables();
  /// Writes the definition, terminal driver, expression, frozen value,
  /// relation index, fixed property and net run tables.
  void writeDefinitionExpressionAndPropertyTables();
  /// Appends the string table and the name index, and writes the header.
  mlir::LogicalResult writeStringsIndexAndHeader();

  sim::SimDesignOp design;
  uint32_t profile;
  bool includeStatements;
  const llvm::DenseMap<uint64_t, uint64_t> &storageOffsets;
  const llvm::DenseMap<uint64_t, uint64_t> &netOffsets;
  const llvm::DenseMap<uint64_t, uint64_t> &driverOffsets;
  const llvm::DenseSet<uint64_t> &exportWrittenStorage;
  const llvm::DenseSet<uint64_t> &exportWrittenNets;

  // The rows of the image tables.
  mlir::SymbolTableCollection classMemberSymbols;
  struct Source {
    std::string file;
    uint64_t lineColumn = 0;
  };
  llvm::DenseSet<mlir::Operation *> explicitlyHandledFixedMetadata;
  struct Record {
    uint32_t kind;
    uint32_t vpiKind;
    uint32_t caps;
    uint64_t id;
    uint64_t scope;
    std::string name;
    mlir::Type type;
    uint64_t stateOffset;
    Source source;
    bool indexName = true;
    mlir::Operation *identity = nullptr;
    // The compiler path has private components (ClassPath.h).
    bool privatePath = false;
  };
  struct StaticObjectRecord {
    uint64_t id = 0;
    uint64_t scope = 0;
    std::string name;
    uint32_t vpiKind = 0;
    uint16_t flags = 0;
    Source source;
    mlir::Operation *identity = nullptr;
  };
  struct StatementRecord {
    sim::SimStatementDeclOp declaration;
    Source source;
    bool hasGeneratedScope = false;
  };
  struct StatementSiteRecord {
    sim::SimStatementSiteDeclOp declaration;
  };
  struct RelationRecord {
    reflection::TableKind sourceTable;
    uint32_t sourceIndex;
    bool iterate;
    uint32_t targetIndexAndTable;
    uint32_t ordinal;
    uint16_t selector;
    uint16_t sourceKindAndTable;
  };
  struct FixedPropertyRecord {
    uint32_t sourceIndexAndTable = 0;
    uint16_t selector = 0;
    uint16_t kindAndFlags = 0;
    uint64_t payload = 0;
    bool optionalImage = false;
    std::string stringPayload;
  };
  struct ClassMemberBindingRecord {
    uint32_t member, owner;
    uint64_t classID, byteOffset;
    uint32_t storage, flags;
    uint64_t eventID;
    std::string name;
  };
  llvm::SmallVector<ClassMemberBindingRecord> classMemberBindings;
  struct ModportBindingRecord {
    uint32_t modport, scope;
    std::string name;
  };
  llvm::SmallVector<ModportBindingRecord> modportBindings;
  struct BoxTypeBindingRecord {
    uint64_t id;
    uint32_t semanticType, physicalType;
  };
  llvm::SmallVector<BoxTypeBindingRecord> boxTypeBindings;
  struct ValueElementBindingRecord {
    reflection::ValueLayoutOwnerKind ownerKind;
    uint32_t ownerIndex, semanticType, physicalType;
  };
  llvm::SmallVector<ValueElementBindingRecord> valueElementBindings;
  struct EventBindingRecord {
    uint32_t event;
    uint64_t id;
  };
  llvm::SmallVector<EventBindingRecord> eventBindings;
  struct TerminalDriverBindingRecord {
    uint32_t terminal, low, high, bit;
  };
  llvm::SmallVector<TerminalDriverBindingRecord> terminalDriverBindings;
  struct EventArrayStorageBindingRecord {
    uint32_t array = 0;
    uint32_t storage = 0;
  };
  llvm::SmallVector<EventArrayStorageBindingRecord> eventArrayStorageBindings;
  struct ThreadOriginBindingRecord {
    uint64_t codeUnit;
    uint32_t statement;
  };
  llvm::SmallVector<ThreadOriginBindingRecord> threadOriginBindings;
  llvm::SmallVector<sim::SimVPILocalDeclOp> localDeclarations;
  llvm::SmallVector<sim::SimVPIForeachDeclOp> foreachDeclarations;
  llvm::DenseMap<std::pair<mlir::Operation *, uint32_t>, uint64_t>
      foreachNullIDs;
  llvm::DenseMap<uint64_t, uint32_t> foreachNullIndices;
  llvm::DenseMap<uint64_t, sim::SimVPIStaticLocalBindingOp> staticLocalBindings;
  llvm::StringMap<sim::SimVPILocalDeclOp> localsBySymbol;
  struct FrameLocalBindingRecord {
    uint64_t id;
    uint32_t object, owner, scope, ordinal;
  };
  llvm::SmallVector<FrameLocalBindingRecord> frameLocalBindings;
  llvm::SmallVector<sim::SimVPICallDeclOp> callDeclarations;
  llvm::StringMap<sim::SimVPICallDeclOp> callRefsBySymbol;
  struct CallSiteBindingRecord {
    uint64_t id;
    uint32_t object, owner, flags, userTaskSlot;
  };
  llvm::SmallVector<CallSiteBindingRecord> callSiteBindings;
  struct CodeUnitScopeBindingRecord {
    uint64_t codeUnitID;
    uint32_t source, flags;
  };
  llvm::SmallVector<CodeUnitScopeBindingRecord> codeUnitScopeBindings;
  llvm::SmallVector<CodeUnitScopeBindingRecord> initializerBindings;
  llvm::SmallVector<sim::SimVPIClassCallDispatchOp>
      classCallDispatchDeclarations;
  struct CallDispatchBindingRecord {
    uint64_t callID, codeUnitID, receiverClassID, slot, signatureID;
  };
  struct ClassDispatchMethodBindingRecord {
    uint64_t classID, slot, signatureID;
    uint32_t codeUnitIndex, flags;
  };
  struct ClassDispatchParentBindingRecord {
    uint64_t classID, parentClassID;
    uint32_t kind, flags;
  };
  llvm::SmallVector<CallDispatchBindingRecord> callDispatchBindings;
  llvm::SmallVector<ClassDispatchMethodBindingRecord>
      classDispatchMethodBindings;
  llvm::SmallVector<ClassDispatchParentBindingRecord>
      classDispatchParentBindings;
  llvm::SmallVector<sim::SimVPIInterfaceCallDispatchOp>
      interfaceCallDeclarations;
  struct InterfaceCallableRecord {
    uint32_t nominal;
    llvm::StringRef name;
    uint16_t kind, flags;
    uint32_t signature;
  };
  struct InterfaceInstanceRecord {
    uint32_t scope, nominal;
  };
  struct InterfaceCallableBindingRecord {
    uint32_t member, scope, declaration, implementation;
  };
  struct InterfaceCallBindingRecord {
    uint64_t id;
    uint32_t member, access;
  };
  llvm::SmallVector<InterfaceCallableRecord> interfaceCallables;
  llvm::SmallVector<InterfaceInstanceRecord> interfaceInstances;
  llvm::SmallVector<InterfaceCallableBindingRecord> interfaceCallableBindings;
  llvm::SmallVector<InterfaceCallBindingRecord> interfaceCallBindings;
  struct CallableSignatureBindingRecord {
    uint32_t unit, signature, flags;
  };
  llvm::SmallVector<CallableSignatureBindingRecord> callableSignatureBindings;
  llvm::DenseSet<uint64_t> interfaceDeclarationIDs;
  struct FrozenValueRecord {
    uint32_t kindAndFlags = 0;
    uint64_t bitWidth = 0;
    uint64_t payloadOffset = 0;
    uint64_t payloadSize = 0;
    mlir::StringAttr literalSpelling;
  };
  struct FrozenValueBindingRecord {
    uint32_t sourceIndexAndTable = 0;
    uint32_t value = 0;
  };
  struct DefinitionRecord {
    sim::SimVPIDefinitionDeclOp declaration;
    Source source;
    uint32_t firstMember = 0;
    uint32_t memberCount = 0;
    uint32_t firstMemberRelation = 0;
    uint32_t memberRelationCount = 0;
  };
  struct DefinitionBindingRecord {
    uint32_t sourceIndexAndTable = 0;
    uint32_t definition = 0;
    uint32_t specialization = UINT32_MAX;
    uint32_t firstMemberEndpoint = 0;
  };
  struct DefinitionMemberRecord {
    sim::SimVPIDefinitionMemberDeclOp declaration;
    Source source;
    uint32_t definition = 0;
  };
  struct DefinitionMemberRelationRecord {
    uint16_t selector = 0;
    uint32_t firstTarget = 0;
    uint32_t targetCount = 0;
  };
  struct DefinitionSpecializationRecord {
    sim::SimVPIDefinitionSpecializationDeclOp declaration;
    uint32_t definition = 0;
    uint32_t firstBinding = 0;
    uint32_t bindingCount = 0;
  };
  struct DefinitionSpecializationBindingRecord {
    uint32_t member = 0;
    uint32_t semanticType = 0;
    sim::SimVPIDefinitionMemberSpecializationOp declaration;
  };
  struct DefinitionParameterValueRecord {
    uint32_t binding = 0;
    uint32_t value = 0;
  };
  struct DefinitionMemberEndpointRecord {
    uint32_t targetIndexAndTable = UINT32_MAX;
  };
  struct DefinitionMemberInstanceRelationRecord {
    uint32_t binding = 0;
    uint32_t memberAndFlags = 0;
    uint16_t selector = 0;
    uint16_t modeAndFlags = 0;
    uint32_t firstTarget = 0;
    uint32_t targetCount = 0;
  };
  struct DefinitionMemberInstanceRelationInverseRecord {
    uint32_t target = 0;
  };
  struct ExpressionRootRecord {
    uint32_t owner, templateIndex, firstLeaf;
    uint16_t selector, mode;
    uint32_t ordinal;
    Source source;
  };
  struct ExpressionTemplateRecord {
    uint32_t definition, firstNode, nodeCount, firstOperand, operandCount;
    uint32_t leafCount, firstLeafShape;
  };
  struct ExpressionNodeRecord {
    uint16_t kind, code;
    uint32_t semantic, firstOperand, operandCount;
    Source source;
    uint32_t frozen;
    mlir::StringAttr clockingName{};
  };
  struct ExpressionLeafShapeRecord {
    uint32_t semantic;
    uint16_t kind;
    mlir::StringAttr identifier{};
  };
  llvm::SmallVector<ExpressionRootRecord> expressionRoots;
  llvm::SmallVector<ExpressionTemplateRecord> expressionTemplates;
  llvm::SmallVector<ExpressionNodeRecord> expressionNodes;
  llvm::SmallVector<uint32_t> expressionOperands, expressionLeaves;
  llvm::SmallVector<std::pair<uint32_t, uint32_t>> expressionBoundMembers;
  llvm::DenseMap<std::pair<uint32_t, uint32_t>, uint32_t> boundMemberIndices;
  llvm::SmallVector<ExpressionLeafShapeRecord> expressionLeafShapes;
  llvm::SmallVector<sim::SimVPIRelationDeclOp> expressionRootDeclarations;
  llvm::StringMap<sim::SimVPIExpressionDeclOp> expressionsBySymbol;
  llvm::DenseMap<mlir::Operation *,
                 llvm::SmallVector<sim::SimVPIRelationDeclOp>>
      expressionChildren;
  llvm::DenseMap<mlir::Operation *,
                 llvm::SmallVector<std::pair<uint32_t, uint32_t>>>
      expressionAttributeGroups;
  struct ExpressionAttributeRecord {
    uint32_t root, node, ordinal, object;
  };
  llvm::SmallVector<ExpressionAttributeRecord> expressionAttributeRecords;
  llvm::SmallVector<uint32_t> expressionAttributeReverse;
  struct ResolvedNetRunRecord {
    uint32_t objectIndex = 0;
    uint32_t netType = 0;
    uint64_t firstBit = 0;
    uint64_t bitCount = 0;
  };
  struct NetDelayRunRecord {
    uint32_t objectIndex = 0;
    uint64_t firstBit = 0;
    uint64_t bitCount = 0;
    std::array<int64_t, 3> delays{};
  };

  // The design's declaration operations, by kind and by symbol, and the rows
  // collected from them.
  llvm::SmallVector<sim::SimScopeDeclOp> scopes;
  llvm::SmallVector<Record> objects;
  llvm::SmallVector<StaticObjectRecord> staticObjects;
  llvm::SmallVector<StatementRecord> statements;
  llvm::SmallVector<StatementSiteRecord> statementSites;
  llvm::SmallVector<sim::SimVPIStatementRelationDeclOp> relationDeclarations;
  llvm::SmallVector<sim::SimVPIRelationDeclOp> generalRelationDeclarations;
  static constexpr uint32_t instanceSelector =
      uint32_t(reflection::VPIRelationKind::InstanceRel);
  llvm::DenseSet<uint64_t> explicitStatementInstances;
  llvm::SmallVector<sim::SimVPIObjectAnchorOp> anchors;
  llvm::SmallVector<sim::SimVPINettypeDeclOp> nettypes;
  llvm::SmallVector<sim::SimVPITypespecDeclOp> typespecs;
  llvm::SmallVector<sim::SimVPIUnresolvedTypeAliasDeclOp> unresolvedAliases;
  llvm::SmallVector<mlir::Operation *> sourceInheritance;
  llvm::StringMap<mlir::Operation *> sourceInheritanceBySymbol;
  llvm::SmallVector<sim::SimVPIClassMemberDeclOp> classMembers;
  llvm::DenseMap<mlir::Operation *, sim::SimClassFieldDeclOp> classMemberFields;
  llvm::DenseSet<uint64_t> classStaticStorage;
  llvm::DenseMap<mlir::Operation *, sim::SimVPIObjectAnchorOp>
      eventArrayStorage;
  llvm::DenseMap<mlir::Operation *, sim::VPITypeSemanticsAttr>
      eventArraySemantics;
  llvm::SmallVector<sim::SimVPIEnumConstDeclOp> enumConstants;
  llvm::DenseMap<uint64_t, sim::SimVPIEnumConstDeclOp> enumConstantsById;
  llvm::SmallVector<sim::SimVPIDefinitionBindingOp> primitiveDefinitionBindings;
  llvm::SmallVector<sim::SimVPIDefinitionDeclOp> definitionDeclarations;
  llvm::SmallVector<sim::SimVPIDefinitionMemberDeclOp>
      definitionMemberDeclarations;
  llvm::SmallVector<sim::SimVPIDefinitionSpecializationDeclOp>
      definitionSpecializationDeclarations;
  llvm::SmallVector<sim::SimVPIDefinitionMemberSpecializationOp>
      definitionMemberSpecializations;
  llvm::SmallVector<sim::SimVPIDefinitionMemberInstanceBindingOp>
      definitionMemberInstanceBindings;
  llvm::SmallVector<sim::SimVPIDefinitionMemberInstanceRelationOp>
      definitionMemberInstanceRelationDeclarations;
  llvm::StringMap<sim::SimVPIDefinitionDeclOp> definitionsBySymbol;
  llvm::StringMap<sim::SimVPIDefinitionMemberDeclOp> definitionMembersBySymbol;
  llvm::StringMap<sim::SimVPIDefinitionSpecializationDeclOp>
      definitionSpecializationsBySymbol;
  llvm::StringMap<sim::SimVPIObjectAnchorOp> anchorsBySymbol;
  llvm::DenseMap<uint64_t, sim::SimVPIObjectAnchorOp> anchorsByInventoryId;
  llvm::StringMap<sim::SimVPINettypeDeclOp> nettypesBySymbol;
  llvm::StringMap<sim::SimVPITypespecDeclOp> typespecsBySymbol;
  llvm::StringMap<sim::SimVPIUnresolvedTypeAliasDeclOp>
      unresolvedAliasesBySymbol;
  llvm::StringMap<sim::SimVPIClassMemberDeclOp> classMembersBySymbol;
  llvm::DenseMap<uint64_t, sim::SimVPITypespecDeclOp>
      anonymousTypespecsByIdentity;
  llvm::SmallVector<RelationRecord> relations;
  llvm::SmallVector<FixedPropertyRecord> fixedProperties;
  llvm::SmallVector<FrozenValueRecord> frozenValues;
  llvm::SmallVector<FrozenValueBindingRecord> frozenValueBindings;
  llvm::SmallVector<uint8_t> frozenValuePayload;
  llvm::SmallVector<DefinitionRecord> definitions;
  llvm::SmallVector<DefinitionBindingRecord> definitionBindings;
  llvm::SmallVector<DefinitionMemberRecord> definitionMembers;
  llvm::SmallVector<DefinitionMemberRelationRecord> definitionMemberRelations;
  llvm::SmallVector<uint32_t> definitionMemberRelationTargets;
  llvm::SmallVector<DefinitionSpecializationRecord> definitionSpecializations;
  llvm::SmallVector<DefinitionSpecializationBindingRecord>
      definitionSpecializationBindings;
  llvm::SmallVector<DefinitionParameterValueRecord> definitionParameterValues;
  llvm::SmallVector<DefinitionMemberEndpointRecord> definitionMemberEndpoints;
  llvm::DenseMap<uint32_t, uint32_t> definitionMemberEndpointOrdinals;
  llvm::SmallVector<uint32_t> definitionEndpointCounts;
  llvm::SmallVector<DefinitionMemberInstanceRelationRecord>
      definitionMemberInstanceRelations;
  llvm::SmallVector<uint32_t> definitionMemberInstanceRelationTargets;
  llvm::SmallVector<DefinitionMemberInstanceRelationInverseRecord>
      definitionMemberInstanceRelationInverses;
  llvm::DenseMap<uint32_t, uint32_t> definitionForSource;
  llvm::SmallVector<ResolvedNetRunRecord> resolvedNetRuns;
  llvm::SmallVector<NetDelayRunRecord> netDelayRuns;

  // Source positions, fixed reflection metadata, fallback names, port metadata
  // and reflectable types.
  static Source sourceForLocation(mlir::LocationAttr sourceLocation);
  Source sourceFor(mlir::Operation *operation);
  static bool hasFixedReflectionMetadata(mlir::Operation *operation);
  static bool sameFixedReflectionMetadata(mlir::Operation *left,
                                          mlir::Operation *right);
  static std::string fallbackName(llvm::StringRef kind, uint64_t id);
  static uint32_t addPortMetadata(sim::SimPortDeclOp port, uint32_t caps);
  bool isReflectableType(mlir::Type type);

  // Port sources and connections.
  struct PortSource {
    llvm::StringRef name;
    uint64_t scope;
    mlir::Type type;
  };
  struct PortConnection {
    uint64_t sourceID;
    bool sourceIsNet;
  };
  llvm::DenseMap<uint64_t, PortSource> storageSources, netSources,
      netIdentitySources;
  llvm::DenseMap<uint64_t, sim::SimPortDeclOp> directStoragePorts,
      directNetPorts, directNetIdentityPorts;
  llvm::DenseMap<uint64_t, uint64_t> declaredPortNets;
  llvm::DenseMap<uint64_t, uint64_t> netIdentityBacking;
  // Net identity records take stable IDs above the physical nets. Unnamed
  // nets count too, though a database without statements leaves them out of
  // netSources.
  uint64_t netCount = 0;
  llvm::DenseMap<uint64_t, PortConnection> wholePortConnections;
  llvm::DenseSet<uint64_t> wholeStoragePortSources, wholeNetPortSources;

  // The named events a database without statements keeps for waveform dumps, by
  // symbol.
  llvm::StringMap<sim::SimVPIObjectAnchorOp> waveformEvents;

  // The calls that class and interface dispatches name, and the root scope.
  llvm::DenseSet<llvm::StringRef> classDispatchCalls;
  llvm::DenseSet<llvm::StringRef> interfaceDispatchCalls;
  sim::SimScopeDeclOp rootScope;

  // Net inventory owners and static lookup names.
  sim::SimVPIObjectAnchorOp
  netInventoryOwner(sim::SimVPIRelationDeclOp relation);
  static bool hasStaticLookupName(const StaticObjectRecord &object);

  // Each record's index in its table, by ID or by declaration operation.
  llvm::DenseMap<uint64_t, uint32_t> scopeIndices, codeUnitObjectIndices,
      statementIndices, statementKinds;
  llvm::DenseMap<mlir::Operation *, uint32_t> objectIndices,
      staticObjectIndices;
  llvm::DenseMap<mlir::Operation *, uint32_t> definitionIndices,
      definitionMemberIndices, definitionSpecializationIndices;
  llvm::DenseMap<uint64_t, uint32_t> canonicalStorageTargetIndices,
      canonicalNetTargetIndices, physicalNetObjectIndices,
      physicalStorageObjectIndices;

  // The automatic traversal edges of an object kind.
  static std::pair<const reflection::VPITraversalDescriptor *,
                   const reflection::VPITraversalDescriptor *>
  automaticEdges(uint32_t sourceKind);

  // Image object references, and the relations, ordinals and anchored objects
  // recorded so far.
  llvm::DenseMap<uint64_t, uint32_t> automaticOrdinals;
  /// The next ordinal of each (packed procedural scope, selector) list that
  /// orderProceduralVariables filled.
  llvm::DenseMap<std::pair<uint32_t, uint32_t>, uint32_t>
      proceduralSelectorOrdinals;
  llvm::DenseSet<std::pair<uint64_t, uint32_t>> relationIdentities;
  struct ImageObjectRef {
    reflection::TableKind table;
    uint32_t index;
    uint32_t vpiKind;
  };
  llvm::DenseMap<mlir::Operation *, ImageObjectRef> anchorRefs, nettypeRefs,
      typespecRefs, classMemberRefs, unresolvedAliasRefs, sourceInheritanceRefs;
  llvm::DenseSet<uint32_t> lexicallyAnchoredObjectIndices;
  llvm::DenseSet<uint32_t> generatedInstanceScopes;
  llvm::DenseSet<mlir::Operation *> serializedNetInventory;
  llvm::DenseMap<std::pair<mlir::Operation *, uint32_t>, uint32_t>
      netInventoryOrdinals;
  llvm::DenseSet<uint64_t> anchoredVariableStorageIDs;
  llvm::DenseMap<uint64_t, ImageObjectRef> codeUnitSourceRefs;
  // The vpiScope target of each statement, by statement index.
  llvm::SmallVector<ImageObjectRef> statementScopeRefs;

  // Relation emission.
  static std::pair<uint64_t, uint32_t> relationIdentity(uint32_t sourceIndex,
                                                        uint16_t selector,
                                                        uint16_t packedSource,
                                                        uint32_t packedTarget);
  mlir::LogicalResult
  addAutomaticRelation(reflection::TableKind sourceTable, uint32_t sourceIndex,
                       uint32_t sourceKind, reflection::TableKind targetTable,
                       uint32_t targetIndex, uint32_t targetKind,
                       reflection::VPIAutomaticRelation automaticKind,
                       uint32_t selectorFilter = 0);
  mlir::LogicalResult addRelation(
      mlir::Operation *sourceOperation, reflection::TableKind sourceTable,
      uint32_t sourceIndex, uint32_t sourceKind, uint32_t selector,
      reflection::VPITraversalMode mode, reflection::TableKind targetTable,
      uint32_t targetIndex, uint32_t targetKind, uint32_t ordinal = 0);

  // Image object references of storage, nets and ports, by ID.
  llvm::DenseMap<uint64_t, ImageObjectRef> storageRefs, netRefs,
      netIdentityRefs, portRefs;

  // The relation index.
  struct RelationIndexRecord {
    uint32_t objectIndex = 0;
    uint32_t firstDimension = UINT32_MAX;
    uint16_t dimensionCount = 0;
    uint16_t flags = 0;
    uint32_t firstKey = UINT32_MAX;
    uint32_t firstOrdinalKey = UINT32_MAX;
  };
  struct RelationIndexDimensionRecord {
    int64_t left = 0;
    int64_t right = 0;
  };
  struct RelationIndexKeyRecord {
    int64_t index = 0;
    uint32_t ordinal = 0;
  };
  struct RelationIndexMemberRecord {
    uint32_t targetIndexAndTable = 0;
    uint32_t relationIndex = 0;
    uint32_t ordinal = 0;
  };
  llvm::SmallVector<RelationIndexRecord> relationIndices;
  llvm::SmallVector<RelationIndexDimensionRecord> relationIndexDimensions;
  llvm::SmallVector<RelationIndexKeyRecord> relationIndexKeys;
  llvm::SmallVector<RelationIndexMemberRecord> relationIndexMembers;

  // Physical references, and the expressions and definition members that
  // relations name.
  std::optional<ImageObjectRef>
  resolvePhysicalReference(mlir::Operation *use,
                           sim::VPIObjectRefAttr reference,
                           llvm::StringRef endpoint);
  sim::SimVPIExpressionDeclOp expressionFor(sim::VPIObjectRefAttr reference);
  sim::SimVPIDefinitionMemberDeclOp
  definitionMemberFor(sim::VPIObjectRefAttr reference);

  // Physical types: the table, its interning map and each object's type index.
  struct TypeRecord {
    uint32_t kind = 0;
    uint32_t flags = 0;
    uint64_t width = 0;
    int64_t left = 0;
    int64_t right = 0;
    uint32_t element = UINT32_MAX;
    uint32_t firstChild = UINT32_MAX;
    uint64_t childCount = 0;
    uint64_t ordinal = 0;
    uint64_t packedOffset = 0;
    std::string name;
  };
  llvm::SmallVector<TypeRecord> types;
  mlir::MLIRContext *signatureContext;
  llvm::DenseMap<std::pair<mlir::Type, mlir::Attribute>, uint32_t> typeIndices;
  bool typeError = false;
  llvm::SmallVector<uint32_t> objectTypeIndices;

  // Physical type interning and type signatures.
  static bool isScalarType(mlir::Type type);
  static llvm::SmallVector<mlir::Type> physicalChildren(mlir::Type type);
  mlir::Attribute sourceSignature(mlir::Type type,
                                  sim::VPITypeSemanticsAttr semantic);
  static mlir::Attribute childSignature(mlir::Attribute signature,
                                        size_t ordinal);
  std::optional<uint32_t> addType(mlir::Type type, mlir::Attribute signature);
  bool classedStorage(sim::SimStorageDeclOp storage);

  // Semantic types and class type bindings.
  llvm::StringMap<ImageObjectRef> semanticIdentityObjects;
  llvm::StringMap<ImageObjectRef> classSpecializationObjects;
  llvm::DenseMap<mlir::Attribute, ImageObjectRef> builtinClassObjects;
  struct SemanticTypeRecord {
    sim::VPITypeSemanticsAttr semantic;
    uint32_t publicVPIKind = 0;
    uint32_t firstEdge = 0;
    uint32_t edgeCount = 0;
    uint32_t aliasObject = UINT32_MAX;
    uint32_t identityTarget = UINT32_MAX;
  };
  struct SemanticTypeEdgeRecord {
    uint32_t child = UINT32_MAX;
    uint32_t role = 0;
    uint32_t flags = 0;
    uint32_t ordinal = 0;
    std::string name;
    uint64_t packedOffset = 0;
  };
  struct SemanticRootBindingRecord {
    uint32_t objectIndexAndTable = 0;
    uint32_t semanticType = 0;
  };
  llvm::SmallVector<SemanticTypeRecord> semanticTypes;
  llvm::SmallVector<SemanticTypeEdgeRecord> semanticTypeEdges;
  llvm::SmallVector<SemanticRootBindingRecord> semanticRootBindings;
  struct ClassTypeBindingRecord {
    uint64_t classID;
    uint32_t typespecIndexAndTable;
  };
  struct SemanticClassBindingRecord {
    uint32_t semanticType;
    uint32_t typespecIndexAndTable;
  };
  llvm::SmallVector<ClassTypeBindingRecord> classTypeBindings;
  llvm::SmallVector<SemanticClassBindingRecord> semanticClassBindings;
  llvm::DenseMap<std::tuple<mlir::Attribute, uint32_t, uint32_t>, uint32_t>
      semanticTypeIndices;
  bool semanticTypeError = false;

  // Semantic type interning.
  bool packSemanticObject(ImageObjectRef reference, uint32_t &packed);
  sim::VPITypeSemanticsAttr
  semanticArrayShape(sim::SimVPIObjectAnchorOp anchor);
  sim::VPITypeSemanticsAttr semanticForObject(mlir::Operation *identity);
  std::optional<uint32_t> internSemanticType(sim::VPITypeSemanticsAttr semantic,
                                             uint32_t identityTarget);
  std::optional<uint32_t> addSemanticType(sim::VPITypeSemanticsAttr semantic);

  // The string table, the image and its table offsets.
  llvm::SmallVector<uint8_t> strings;
  llvm::StringMap<uint64_t> stringOffsets;
  llvm::SmallVector<uint8_t> output;
  uint64_t scopeOffset;
  llvm::DenseMap<uint64_t, uint64_t> scopeOffsets;
  uint64_t objectOffset;
  uint64_t typeOffset;
  uint64_t statementOffset;
  uint64_t statementSiteOffset;
  uint64_t relationOffset;
  bool hasSemanticDirectory;
  uint64_t semanticDirectoryOffset;
  llvm::SmallVector<std::pair<uint64_t, uint64_t>> coverageScopeBindings;
  uint64_t coverageScopeDirectoryOffset;
  uint64_t semanticTypeOffset;
  uint64_t semanticTypeEdgeOffset;
  uint64_t semanticRootBindingOffset;
  uint64_t classTypeBindingOffset;
  uint64_t semanticClassBindingOffset;
  uint64_t classMemberBindingOffset;
  uint64_t modportBindingOffset;
  uint64_t boxTypeBindingOffset;
  uint64_t valueElementBindingOffset;
  uint64_t eventBindingOffset;
  uint64_t eventArrayStorageBindingOffset;
  uint64_t threadOriginBindingOffset;
  uint64_t callSiteBindingOffset;
  uint64_t frameLocalBindingOffset;
  uint64_t callDispatchBindingOffset;
  uint64_t classDispatchMethodBindingOffset;
  uint64_t classDispatchParentBindingOffset;
  uint64_t interfaceCallableOffset;
  uint64_t interfaceInstanceOffset;
  uint64_t interfaceCallableBindingOffset;
  uint64_t interfaceCallBindingOffset;
  uint64_t callableSignatureBindingOffset;
  uint64_t codeUnitScopeBindingOffset;
  uint64_t initializerBindingOffset;
  uint64_t expressionRootBindingOffset;
  uint64_t expressionTemplateOffset;
  uint64_t expressionNodeOffset;
  uint64_t expressionOperandOffset;
  uint64_t expressionLeafOffset;
  uint64_t expressionBoundMemberOffset;
  uint64_t expressionLeafShapeOffset;
  uint64_t terminalDriverBindingOffset;
  uint64_t expressionAttributeOffset;
  uint64_t expressionAttributeReverseOffset;
  uint64_t relationIndexOffset;
  uint64_t relationIndexDimensionOffset;
  uint64_t relationIndexKeyOffset;
  uint64_t relationIndexMemberOffset;
  uint64_t fixedPropertyOffset;
  uint64_t resolvedNetRunOffset;
  uint64_t netDelayRunOffset;
  uint64_t staticObjectOffset;
  uint64_t definitionOffset;
  uint64_t definitionBindingOffset;
  uint64_t definitionMemberOffset;
  uint64_t definitionMemberRelationOffset;
  uint64_t definitionMemberRelationTargetOffset;
  uint64_t definitionSpecializationOffset;
  uint64_t definitionSpecializationBindingOffset;
  uint64_t definitionParameterValueOffset;
  uint64_t definitionMemberEndpointOffset;
  uint64_t definitionMemberInstanceRelationOffset;
  uint64_t definitionMemberInstanceRelationTargetOffset;
  uint64_t definitionMemberInstanceRelationInverseOffset;
  uint64_t frozenValueOffset;
  uint64_t frozenValueBindingOffset;
  uint64_t frozenValuePayloadOffset;
  uint64_t stringOffset;
  uint64_t indexOffset = 0;

  // String interning.
  uint64_t intern(llvm::StringRef value);
};

} // namespace talos::bytecode

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOBYTECODE_DESIGNDATABASESERIALIZER_H
