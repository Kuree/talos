//===- DesignDescriptorMaterializer.h - Descriptor state --------*- C++ -*-===//
//
// The state of materializing one design's descriptors, and the phases that do
// it, in these files:
// - PrepareTopology.cpp: materializeDesignDescriptors, run(), which calls the
//   phases in order, and the member functions and helpers several files call;
// - PrepareTopologyAnchors.cpp: the definitions, array shapes and anchor
//   sources, and the anchor declarations;
// - PrepareTopologyDefinitions.cpp: definition members, specializations and
//   original defaults, scope-owned statements, references and anchor types;
// - PrepareTopologyTypespecs.cpp: nettype, alias, class, builtin, interface
//   and enum typespecs, parameter defaults and class relations;
// - PrepareTopologyDescriptors.cpp: storage, net and event descriptors, class
//   property bindings, rand modes, aliases, port relations and declared nets;
// - PrepareTopologyRelations.cpp: casts and providers, clocking, defparam and
//   port connections, instance member, statement and terminal relations, and
//   procedural typespecs.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DESIGNDESCRIPTORMATERIALIZER_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DESIGNDESCRIPTORMATERIALIZER_H

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareExpressions.h"
#include "PrepareTopology.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Reflection/VPIObjectModel.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSet.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <utility>

namespace talos::simlowering {

// Defined in PrepareTopology.cpp.

/// The VPI constant of `strength`: vpiSupplyDrive, vpiStrongDrive,
/// vpiPullDrive, vpiWeakDrive or vpiHiZ.
int32_t vpiDriveStrength(semantic::SVDriveStrength strength);

/// The static storage view `expression` selects: a named or hierarchical
/// value, or a member access or a constant-index element or range select of
/// one; failure for any other expression or a view it cannot represent.
mlir::FailureOr<StaticStorageView>
getStaticStorageView(mlir::Operation *expression);

/// Whether `op` is the compiler-generated return variable of a static
/// subroutine.
bool isStaticReturnVariable(mlir::Operation *op);

/// Materializes one design's descriptors: run() calls the phases in order. The
/// members are materializeDesignDescriptors' parameters and the state the
/// phases share.
class DesignDescriptorMaterializer {
public:
  DesignDescriptorMaterializer(
      mlir::ModuleOp module, sim::SimDesignOp design,
      semantic::SVRootSymbolOp semanticRoot,
      const PreparedPortAliases &portAliases,
      const PreparedScopeDeclarations &scopes,
      const PreparedClassDeclarations &classes, uint64_t designPrecisionFs,
      bool preserveVPIMethodBindings, bool preserveVPIBoxBindings,
      PreparedScopedDeclarations &scopedDeclarations,
      PreparedConcurrentAssertions &assertions,
      llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
          &primitiveTerminals,
      mlir::OpBuilder &builder)
      : module(module), design(design), semanticRoot(semanticRoot),
        portAliases(portAliases), scopes(scopes), classes(classes),
        designPrecisionFs(designPrecisionFs),
        preserveVPIMethodBindings(preserveVPIMethodBindings),
        preserveVPIBoxBindings(preserveVPIBoxBindings),
        scopedDeclarations(scopedDeclarations), assertions(assertions),
        primitiveTerminals(primitiveTerminals), builder(builder) {}

  // expressions views the member descriptors: a copy would point into the
  // original.
  DesignDescriptorMaterializer(const DesignDescriptorMaterializer &) = delete;
  DesignDescriptorMaterializer &
  operator=(const DesignDescriptorMaterializer &) = delete;

  /// The design's descriptors by hierarchical path, or failure().
  mlir::FailureOr<llvm::StringMap<DescriptorInfo>> run();

private:
  // The phases of run(), in the order it calls them.

  /// Whether toggle coverage keeps source types, and the kind and name of each
  /// definition.
  void collectDefinitionKinds();
  /// The ranges and member indices of instance arrays and generate-block
  /// arrays, and the scalar and array named events among the variables.
  void collectArrayShapes();
  /// The source objects that own static VPI records, with their kinds, the
  /// labeled assertions, the assertion clocks and the scope imports.
  void collectAnchorSources();
  /// Converts the parameters' types and values in parallel and assigns each
  /// anchor source its symbol and inventory id.
  mlir::LogicalResult prepareAnchorTables();
  /// The typespec symbol of each class type and the anchor symbol of its
  /// definition.
  void nameClassSymbols();
  /// Creates the VPI object anchor of every anchor source, and collects the
  /// clocking, modport, defparam and assertion records that later phases use.
  void emitAnchorDeclarations();
  /// Declares the parameter and IO members of each definition, checking that
  /// its instances agree, and plans the instances that bind them.
  mlir::LogicalResult planDefinitionMembers();
  /// Declares the continuous assignments and net aliases of each scope, and
  /// creates the UDP definitions with their anchors.
  void planScopeOwnedStatements();
  /// Creates the anchors of named event array elements, collects the design's
  /// objects, indexes the nettypes and type aliases by symbol, checks that
  /// every alias the typedef layers of the objects, port connections and ref
  /// and interface views name resolves, and gives each alias its typespec
  /// symbol.
  void resolveSemanticReferences();
  /// Sets the VPI types of modport IO declarations, assertion declaration
  /// ports and parameters whose types use typedefs.
  mlir::LogicalResult completeAnchorTypes();
  /// Gives each definition instance a specialization, shared by instances with
  /// the same member types and values, and links its parameters to it.
  mlir::LogicalResult specializeDefinitionInstances();
  /// Emits each definition's original parameter defaults and the explicit
  /// parameter assignments of its instances.
  mlir::LogicalResult materializeDefinitionDefaults();
  /// Emits the nettype declarations and the typedef typespecs of the source
  /// type aliases.
  void emitNettypeAndAliasTypespecs();
  /// Emits the typespecs of class members, type aliases and class
  /// specializations, interns the builtin class base typespecs, and clones the
  /// member anchors into each class specialization.
  void emitClassAndBuiltinTypespecs();
  /// Emits the default expressions of the parameter views and the extends and
  /// derived-class relations of the classes.
  void emitParameterAndClassRelations();
  /// Emits a typespec for each virtual interface type and modport found in the
  /// design, and relates the interface typespec aliases to their parents.
  void emitInterfaceTypespecs();
  /// Emits the standalone enum typespecs and the enum constants, and resolves
  /// the scope imports to their package declarations.
  mlir::LogicalResult emitEnumTypespecsAndImports();
  /// Emits the storage, net and event descriptors of the design's objects,
  /// and binds each scalar named event's anchor to its descriptor.
  void emitDescriptors();
  /// Binds class properties to their fields, the mailbox put arguments to box
  /// types, and creates the mode storage of static constraint blocks.
  void emitClassPropertyBindings();
  /// Creates the rand_mode storage of static random properties, and gives each
  /// port alias the descriptor of its canonical target.
  void emitRandModesAndAliasDescriptors();
  /// Gives interface modport members the descriptors of their targets, and
  /// emits the ref member port relations and the port declarations.
  void emitInterfaceAliasesAndPortRelations();
  /// Records the declared nets, creating a net identity for each one that
  /// aliases a resolved net, and relates them to their owners and ports.
  void emitDeclaredNets();
  /// Records the declared type of explicit casts, creates the expression
  /// materializer, and relates each interface prototype to its provider.
  mlir::LogicalResult recordCastTypesAndProviders();
  /// Emits the relations of the default and global clocks, clocking events,
  /// expressions and skews, modport expressions, defparams, port connections,
  /// variable initializers and scope imports.
  mlir::LogicalResult emitClockingDefparamsAndPortConnections();
  /// Binds each port member of every definition instance to the object it is
  /// connected to there, when that object is a legal endpoint.
  mlir::LogicalResult emitInstanceMemberRelations();
  /// Emits the relations of the scope-owned statements and the terminals of
  /// primitive instances, then the sorted reverse relations.
  void emitStatementAndTerminalRelations();
  /// Freezes the declared types of procedural declarations and interns the
  /// builtin class typespecs found in the design.
  void freezeProceduralTypespecs();

  mlir::ModuleOp module;
  sim::SimDesignOp design;
  semantic::SVRootSymbolOp semanticRoot;
  const PreparedPortAliases &portAliases;
  const PreparedScopeDeclarations &scopes;
  const PreparedClassDeclarations &classes;
  uint64_t designPrecisionFs;
  bool preserveVPIMethodBindings;
  bool preserveVPIBoxBindings;
  PreparedScopedDeclarations &scopedDeclarations;
  PreparedConcurrentAssertions &assertions;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      &primitiveTerminals;
  mlir::OpBuilder &builder;

  // The descriptors with their next storage, net and event ids, the error flag,
  // the design's objects, whether coverage keeps source types, the event cell
  // paths, the VPI object kind, and the definitions' kinds and names.
  llvm::StringMap<DescriptorInfo> descriptors;
  uint64_t nextStorageId = 0;
  uint64_t nextNetId = 0;
  uint64_t nextEventId = 0;
  bool invalid = false;
  llvm::SmallVector<mlir::Operation *> designObjects;
  bool retainCoverageSourceTypes = false;
  const llvm::StringSet<> &eventCellPaths = portAliases.eventCellPaths;
  using VPIKind = reflection::VPIObjectKind;
  llvm::StringMap<semantic::SVDefinitionKind> definitionKinds;
  llvm::StringMap<mlir::StringAttr> definitionNames;

  // The VPI kinds of a primitive and of an instance leaf, and a primitive
  // terminal's direction.
  VPIKind primitiveKind(semantic::SVPrimitiveInstanceSymbolOp primitive);
  static uint32_t
  primitiveTerminalDirection(semantic::SVPrimitiveInstanceSymbolOp primitive,
                             size_t index, mlir::Operation *terminal);
  std::optional<VPIKind> instanceLeafKind(mlir::Operation *leaf);

  // The array shapes: fixed ranges and kinds, sparse indices, the relation
  // array members, and the named event arrays and scalars.
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<int64_t>>
      fixedArrayRanges;
  llvm::DenseMap<mlir::Operation *, VPIKind> fixedArrayKinds;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<int64_t>>
      sparseArrayIndices;
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> relationArrayMemberRoots;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<int64_t>>
      relationArrayMemberIndices;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<int64_t>>
      namedEventArrayRanges;
  llvm::DenseSet<mlir::Operation *> scalarNamedEvents;

  // The anchor sources and their kinds, the labeled assertions and their
  // clocks, the import sources, the clocking events, expressions and skews, the
  // modport expressions, the defparams, and the default and global clocks.
  llvm::DenseMap<mlir::Operation *,
                 std::pair<VPIKind, semantic::SVConcurrentAssertionStatementOp>>
      labeledAssertionSources;
  llvm::DenseMap<mlir::IntegerAttr, mlir::Operation *> assertionClocks;
  llvm::SmallVector<mlir::Operation *> anchorSources;
  llvm::SmallVector<std::pair<mlir::Operation *, mlir::ArrayAttr>>
      importSources;
  llvm::SmallVector<std::pair<mlir::Operation *, sim::SimVPIObjectAnchorOp>>
      clockingEvents;
  llvm::SmallVector<std::pair<mlir::Operation *, sim::SimVPIObjectAnchorOp>>
      clockingExpressions, modportExpressions;
  llvm::SmallVector<
      std::pair<semantic::SVDefParamSymbolOp, sim::SimVPIObjectAnchorOp>>
      defparams;
  llvm::SmallVector<std::tuple<mlir::Operation *, sim::SimVPIObjectAnchorOp,
                               reflection::VPIRelationKind>>
      clockingSkews;
  llvm::DenseMap<mlir::Operation *, std::array<mlir::Operation *, 2>>
      defaultClockingSkews;
  llvm::SmallVector<std::pair<sim::SimVPIObjectAnchorOp, mlir::SymbolRefAttr>>
      defaultClocks;
  llvm::SmallVector<
      std::pair<sim::SimVPIObjectAnchorOp, sim::SimVPIObjectAnchorOp>>
      globalClocks;
  llvm::DenseMap<mlir::Operation *, VPIKind> anchorKinds;

  // Whether a source is a clocking delay, and the retention of a clocking skew.
  static bool isClockingDelay(mlir::Operation *source);
  void retainClockingSkew(mlir::Operation *delay,
                          sim::SimVPIObjectAnchorOp owner, bool input);

  // The anchors' symbols, inventory ids and declarations, the builtin primitive
  // definitions, and the parameter views, payloads and indices.
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> anchorSymbols;
  llvm::StringMap<mlir::FlatSymbolRefAttr> builtinPrimitiveDefinitions;
  llvm::DenseMap<mlir::Operation *, uint64_t> anchorInventoryIds;
  llvm::DenseMap<mlir::Operation *, sim::SimVPIObjectAnchorOp>
      anchorDeclarations;
  llvm::DenseMap<mlir::Operation *,
                 llvm::SmallVector<sim::SimVPIObjectAnchorOp>>
      parameterViews;
  llvm::SmallVector<mlir::Operation *> parameterViewSources;
  struct ParameterPayload {
    sim::VPITypeSemanticsAttr type;
    sim::FrozenConstantAttr value;
  };
  llvm::SmallVector<ParameterPayload> parameterPayloads;
  llvm::SmallVector<size_t> parameterIndices;

  // Recording a parameter's declaration view.
  void addParameterView(mlir::Operation *source,
                        sim::SimVPIObjectAnchorOp view);

  // The classes' typespec and definition symbols, the lexical class symbol
  // tables, and the next anchor ordinals.
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      classTypespecSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      classDefinitionSymbols;
  mlir::SymbolTableCollection lexicalClassSymbols;
  llvm::DenseMap<mlir::Operation *, uint64_t> nextAnchorOrdinal;

  // Whether a class type has a separate lexical class, and the VPI properties
  // of a driver, of an identity and of a net.
  static bool hasSeparateLexicalClass(semantic::SVClassTypeOp classType);
  sim::VPIPropertySetAttr driverProperties(mlir::Operation *source);
  sim::VPIPropertySetAttr
  identityProperties(mlir::Operation *source, VPIKind sourceKind,
                     semantic::SVConcurrentAssertionStatementOp assertion = {});
  sim::VPIPropertySetAttr netProperties(semantic::SVNetSymbolOp net);

  // The definitions' member plans and instance plans, and the next member and
  // specialization ids.
  struct DefinitionMemberSignature {
    std::string name;
    mlir::Location location;
    sim::VPIIODirection direction = sim::VPIIODirection::Undefined;
    VPIKind kind = VPIKind::IODecl;
    bool localParam = false;
    bool explicitRange = false;
    bool unavailableDefault = false;
    mlir::ArrayAttr originalDefault{};
  };
  struct DefinitionMemberPlan {
    bool initialized = false;
    llvm::SmallVector<DefinitionMemberSignature> signatures;
    llvm::SmallVector<mlir::FlatSymbolRefAttr> memberSymbols;
    llvm::DenseMap<mlir::Attribute, mlir::FlatSymbolRefAttr> specializations;
  };
  struct DefinitionInstancePlan {
    semantic::SVInstanceBodySymbolOp body;
    sim::SimScopeDeclOp scope;
    mlir::FlatSymbolRefAttr definition;
    llvm::SmallVector<mlir::Operation *> members;
  };
  llvm::StringMap<DefinitionMemberPlan> definitionMemberPlans;
  llvm::SmallVector<DefinitionInstancePlan> definitionInstancePlans;
  uint64_t nextDefinitionMemberId = 0;
  uint64_t nextDefinitionSpecializationId = 0;

  // The key of a parameter's original default.
  mlir::FailureOr<mlir::ArrayAttr>
  originalDefaultKey(mlir::Operation *parameter);

  // The scope-owned statement plans and the next synthetic inventory id.
  struct ScopeOwnedStatementPlan {
    mlir::Operation *source;
    uint64_t statementId;
    uint64_t scopeId;
    VPIKind kind;
    mlir::Operation *lhs = nullptr;
    mlir::Operation *rhs = nullptr;
  };
  llvm::SmallVector<ScopeOwnedStatementPlan> scopeOwnedStatementPlans;
  uint64_t nextSyntheticInventoryId;

  // The pending typespec symbols, the nettypes, the type aliases and their
  // symbols, and the anchors by semantic reference.
  llvm::DenseSet<mlir::Attribute> pendingTypespecSymbols;
  llvm::SmallVector<semantic::SVNetTypeOp> sourceNettypes;
  llvm::DenseMap<mlir::Attribute, semantic::SVNetTypeOp> nettypesByReference;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> nettypeSymbols;
  llvm::DenseMap<mlir::Attribute, mlir::Operation *> anchorsBySemanticReference;
  llvm::DenseMap<mlir::Attribute, semantic::SVTypeAliasTypeOp>
      aliasesBySymbolReference;
  llvm::SmallVector<semantic::SVTypeAliasTypeOp> typeAliases;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> aliasSymbols;
  // The typedefs of the first instance of each interface, by the interface's
  // identity and the typedef's path in it.
  llvm::DenseMap<std::pair<mlir::Attribute, mlir::Attribute>, mlir::Operation *>
      interfaceTypedefs;

  // A member's owner anchor and procedural owner, a symbol's semantic
  // reference, and the resolution of a nettype or type alias reference.
  mlir::FlatSymbolRefAttr ownerAnchorFor(mlir::Operation *member);
  void indexInterfaceTypedefs();
  /// The typedef in an instance that one in the body typing a virtual
  /// interface stands for, or null.
  mlir::Operation *typedefInInstanceFor(semantic::SVTypeAliasTypeOp alias);
  /// Whether VPI has no object for `alias`, so that no typespec names it.
  bool hasNoTypespec(semantic::SVTypeAliasTypeOp alias);
  mlir::Operation *proceduralOwnerFor(mlir::Operation *member);
  mlir::SymbolRefAttr
  getSemanticSymbolReference(mlir::Operation *symbol,
                             bool collapseTransparentWrappers = false);
  semantic::SVNetTypeOp resolveSourceNettype(mlir::SymbolRefAttr reference);
  semantic::SVTypeAliasTypeOp resolveAlias(mlir::Operation *,
                                           mlir::SymbolRefAttr reference);

  // An owner's typedef layers, remapped to the typespec symbols.
  mlir::FailureOr<mlir::ArrayAttr> remapTypedefLayers(mlir::Operation *owner,
                                                      mlir::ArrayAttr layers);
  mlir::ArrayAttr typedefLayersFor(mlir::Operation *owner);

  // The port connections by formal symbol.
  llvm::DenseMap<mlir::Attribute, semantic::SVPortConnectionOp>
      connectionsByFormalSymbol;

  // The next typespec id and the enum typespecs by identity.
  uint64_t nextTypespecId = 0;
  llvm::DenseMap<mlir::Attribute, mlir::FlatSymbolRefAttr>
      enumTypespecsByIdentity;

  // A VPI type with its aliases remapped, an enum's identity, and a class
  // property's VPI properties.
  mlir::FailureOr<sim::VPITypeSemanticsAttr>
  remapVPITypeAliases(mlir::Operation *owner,
                      sim::VPITypeSemanticsAttr current);
  mlir::Attribute getEnumIdentity(mlir::Operation *operation,
                                  sim::VPITypeSemanticsAttr type);
  sim::VPIPropertySetAttr classPropertyFacts(mlir::Operation *source,
                                             uint32_t kind);

  // The builtin classes' sources and typespecs, whether the standard package
  // exists, and the builtin base typespecs.
  llvm::DenseMap<mlir::Attribute, mlir::Operation *> builtinClassSources;
  bool hasStandardPackage = false;
  llvm::DenseMap<mlir::Attribute, mlir::FlatSymbolRefAttr>
      builtinClassTypespecs;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      builtinBaseTypespecs;

  // Whether a VPI type kind is a builtin class, the retention of a class's
  // local name, and the interning of a builtin typespec.
  static bool isBuiltinVPIClass(sim::VPITypeKind kind);
  void retainClassLocalName(mlir::Operation *source,
                            sim::SimVPITypespecDeclOp declaration);
  mlir::FlatSymbolRefAttr
  internBuiltinTypespec(sim::VPITypeSemanticsAttr semantic,
                        mlir::Operation *use, bool requireSource);

  // The imports by lexical scope.
  // Keep the exact lexical owner. Procedural blocks acquire their VPI IDs
  // later, while a package or instance already has an immutable anchor.
  llvm::SmallVector<
      std::pair<mlir::Operation *, llvm::SmallVector<mlir::Operation *>>>
      scopeImports;

  // The retention of a VPI type for a persistent owner and of a source type
  // identity.
  sim::VPITypeSemanticsAttr retainVPITypeForPersistentOwner(
      mlir::Operation *owner, sim::VPITypeSemanticsAttr type,
      mlir::IntegerAttr propagatedTypeIdentity = {});
  void retainVPISourceTypeIdentity(mlir::Operation *source,
                                   mlir::Operation *declaration,
                                   sim::VPITypeSemanticsAttr retainedType);

  // The scope declarations by id, and the declared ports and net ports.
  llvm::DenseMap<uint64_t, sim::SimScopeDeclOp> scopeDeclarationsById;
  llvm::SmallVector<std::pair<sim::SimPortDeclOp, semantic::SVPortConnectionOp>>
      declaredNetPorts, declaredPorts;

  // The declared nets by path and by backing net, and the reverse relations.
  struct DeclaredNetObject {
    sim::VPIObjectRefAttr reference;
    uint32_t vpiKind;
    uint64_t scopeId;
    mlir::Type type;
    uint64_t backingNetId;
  };
  llvm::StringMap<DeclaredNetObject> declaredNets;
  llvm::DenseMap<uint64_t, llvm::SmallVector<DeclaredNetObject, 2>>
      declaredNetsByBacking;
  struct ReverseRelation {
    sim::VPIObjectRefAttr source;
    uint32_t selector;
    sim::VPIObjectRefAttr target;
    mlir::Location location;
  };
  llvm::SmallVector<ReverseRelation> reverseRelations;

  // The expression materializer.
  std::optional<VPIExpressionMaterializer> expressions;

  // The relation from a VPI object to its clocking block.
  void connectClockingBlock(sim::SimVPIObjectAnchorOp owner,
                            sim::SimVPIObjectAnchorOp clock,
                            reflection::VPIRelationKind selector);

  // The direct connectivity endpoint.
  struct DirectEndpoint {
    sim::VPIObjectRefAttr reference;
    const DescriptorInfo *descriptor;
    uint32_t vpiKind;
    uint64_t scopeId;
    mlir::Type type;
  };

  // The endpoint of a path or of a whole-declaration expression, if direct.
  std::optional<DirectEndpoint> directEndpointForPath(llvm::StringRef path);
  std::optional<DirectEndpoint> directEndpoint(mlir::Operation *expression);
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_DESIGNDESCRIPTORMATERIALIZER_H
