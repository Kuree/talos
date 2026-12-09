//===- SimulationDesignVerifier.h - Design region verifier ------*- C++ -*-===//
//
// The verification of a design's regions as a whole
// (SimDesignOp::verifyRegions): DesignVerifier, whose phases are in these
// files:
// - SimulationDesignVerifier.cpp: run(), which calls the phases in order, the
//   declaration inventory, the descriptors, the DPI lexical scopes, the scope
//   and net references and omitted charge decay;
// - SimulationDesignVerifierDefinitions.cpp: VPI definition members, instance
//   bindings and relations;
// - SimulationDesignVerifierAnchors.cpp: VPI object anchors;
// - SimulationDesignVerifierTypes.cpp: typespecs, type references, class
//   members, nettype aliases, type semantics, enum constants and classes;
// - SimulationDesignVerifierCode.cpp: VPI locals, class dispatch calls,
//   code-unit bindings, calls, thread origins, statements and their relations,
//   and executable functions' descriptors;
// - SimulationDesignVerifierRelations.cpp: net identities, general VPI
//   relations, source expressions and net identities' vpiSimNet relations.
// This is an implementation detail of TalosSimulationIR and not part of the
// dialect's public interface.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_DIALECT_SIMULATION_SIMULATIONDESIGNVERIFIER_H
#define TALOS_LIB_DIALECT_SIMULATION_SIMULATIONDESIGNVERIFIER_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <cstdint>

namespace talos::sim {

/// The verification of a design's regions as a whole (SimDesignOp::
/// verifyRegions): its declarations' inventories, identities, relations and
/// the contracts between them.
class DesignVerifier {
public:
  explicit DesignVerifier(SimDesignOp design) : design(design) {}

  /// Verifies the design. Returns failure at the first violation found, which
  /// has been diagnosed by then.
  mlir::LogicalResult run();

private:
  // The phases of run(), in the order it calls them. Each returns failure at
  // the first violation it finds, which has been diagnosed by then (by the
  // phase or, for an argument without a capture kind, by the function's own
  // verifier).

  /// Collects the design's declarations by kind and id in one pass over its
  /// body; verifies that each kind's ids are unique, that at most one scope is
  /// a root (verifyDescriptors requires one), and that source process names,
  /// class call dispatch contracts and primitive definition bindings are
  /// unique.
  mlir::LogicalResult collectDeclarations();

  /// Verifies the VPI definitions' members: unique names, ordinals dense in
  /// declaration order, parameters that are shared members or instance anchors
  /// but not both, a specialization for every definition with members, and
  /// specializations that bind every member once.
  mlir::LogicalResult verifyDefinitionMembers();

  /// Verifies each scope's definition member instance bindings: members of the
  /// scope's definition, each bound once; parameter overrides that name exact
  /// nonlocal parameters of child instances; and IO and expression endpoints
  /// that are whole storages or declared nets of the right scope, direction and
  /// type.
  mlir::LogicalResult verifyMemberInstanceBindings();

  /// Verifies the definition member instance relations: generated RefObj
  /// traversals from a member with an expression endpoint to a canonical port
  /// of the instance or of a descendant, with dense ordinals and one reference
  /// connection per target port.
  mlir::LogicalResult verifyMemberInstanceRelations();

  /// Verifies that modport names are unique in each interface and constraint
  /// names in each class, and that each VPI array's members carry exact
  /// in-range source indices, one member per source coordinate.
  mlir::LogicalResult verifyAnchorMembers();

  /// Verifies the VPI identities that storages delegate to named-event-array
  /// anchors: matching scope, name and array shape, and one storage per
  /// identity.
  mlir::LogicalResult verifyDelegatedAnchors();

  /// Verifies the typespecs (unique anonymous enum identities, interface and
  /// modport specializations, typedef names, builtin class types and class
  /// specializations), the lexical class types and their extends occurrences
  /// (acyclic, with parameter assignments in dense declaration order), and the
  /// type references of every typespec and nettype.
  mlir::LogicalResult verifyTypespecs();

  /// Verifies the class methods, properties and fields and their type
  /// references: unique in their owner; methods and fields of a canonical class
  /// specialization that their lexical owner defines, static fields backed by
  /// matching storage.
  mlir::LogicalResult verifyClassMembers();

  /// Verifies that the direct nettype aliases are acyclic.
  mlir::LogicalResult verifyNettypeAliases();

  /// Verifies the VPI type semantics of every declaration that carries them,
  /// that box type IDs are unique, and that each anonymous enum value names an
  /// anonymous enum typespec.
  mlir::LogicalResult verifyTypeSemantics();

  /// Verifies that each enum typespec's constants have unique ordinals, dense
  /// in declaration order.
  mlir::LogicalResult verifyEnumConstants();

  /// Verifies the VPI locals, foreach declarations and static locals and their
  /// type references: their owning code units, statement scopes, foreach
  /// statements, collections and indices, and storages; unique names, and
  /// nonnegative ordinals dense and unique in each procedural scope.
  mlir::LogicalResult verifyLocals();

  /// Verifies that each executable virtual call agrees with its VPI class call
  /// dispatch contract.
  mlir::LogicalResult verifyClassDispatchCalls();

  /// Verifies the source scope bindings of internal tasks' and functions' code
  /// units and the initializer bindings of static storages: matching callable
  /// anchors and scopes, one binding each.
  mlir::LogicalResult verifyCodeUnitBindings();

  /// Verifies the VPI call declarations (owners, statement aliases and
  /// callees), that their user system task slots are unique and dense, and that
  /// every user system task's slot has a call declaration.
  mlir::LogicalResult verifyCalls();

  /// Verifies each code unit's thread origin: one legal behavioral statement of
  /// its scope.
  mlir::LogicalResult verifyThreadOrigins();

  /// Verifies the statement sites' callback phases against their statements'
  /// policies, and the statements' lexical owners and acyclic parent
  /// statements.
  mlir::LogicalResult verifyStatements();

  /// Verifies the optional statement relations: when present, each statement
  /// has exactly one semantic containment edge, from its structural parent (a
  /// scope, code unit, statement or VPI anchor) of a matching VPI kind, along a
  /// legal statement-containment traversal of the generated object model;
  /// ordinals are dense for each source, selector and access mode, a vpi_handle
  /// relation has at most one target, and a dual-mode relation merges both
  /// modes at ordinal zero.
  mlir::LogicalResult verifyStatementRelations();

  /// Verifies the VPI net identities: known scopes, backing nets of the same
  /// width, and unique declared net hierarchies.
  mlir::LogicalResult verifyNetIdentities();

  /// Verifies the general, non-containment VPI relations: legal traversals of
  /// the generated object model between exactly identified endpoints, attribute
  /// owners and parents, specify path terminals, clocking and delay operands,
  /// unique targets and dense ordinals for each source, selector and access
  /// mode, and at most one vpi_handle target; the relations that typed
  /// declarations or lexical owners supply (source inheritance, unresolved
  /// typedefs, class parameters, clocking IO, assertion locals) must not
  /// appear. Records the relations, sorted by source, selector, mode and
  /// ordinal, and each net identity's vpiSimNet relation.
  mlir::LogicalResult verifyGeneralRelations();

  /// Verifies the property arguments' counts and, unless the inventory was
  /// pruned, the original expression trees the relations describe: owned
  /// operations and constants in operand order with their operators' arity, and
  /// parameter and class actual references to exact preceding declarations.
  mlir::LogicalResult verifyExpressions();

  /// Verifies that each net identity has one vpiSimNet relation, to its backing
  /// net.
  mlir::LogicalResult verifyNetIdentitySimNets();

  /// Verifies the virtual interface bindings, that the container element
  /// descriptors sharing an element type ID agree on its shape, that the design
  /// has a root scope descriptor, and that the ids of each declaration kind are
  /// dense from zero.
  mlir::LogicalResult verifyDescriptors();

  /// Verifies the VPI object anchors: their enclosing scopes and their backing
  /// scopes, storages, nets and code units, each physical backing used once;
  /// unique ordinals, dense under each lexical parent, and acyclic lexical
  /// parents; clocking IO names; primitive delay actors, delay cells and input
  /// counts; and that the class IDs are dense from one.
  mlir::LogicalResult verifyAnchors();

  /// Verifies the classes: known bases that are neither interface nor final
  /// classes, implemented interface classes and their methods' implementations
  /// of matching kind and signature, unique property ordinals and virtual
  /// method slots, dense interface method ordinals, and acyclic class and
  /// interface inheritance.
  mlir::LogicalResult verifyClasses();

  /// Verifies the root scope's DPI lexical scopes: dense IDs, unique names,
  /// parents before children, and no precision finer than the design's.
  mlir::LogicalResult verifyLexicalScopes();

  /// Verifies the declarations' scope, code-unit and statement references
  /// (parent scopes before their children, source processes nested in their
  /// code unit's scope), the net and source descriptors of drivers and ports (a
  /// port's bit range and state domain), the net connections' descriptors, bit
  /// runs and state domains, and the dominant endpoints of mixed net
  /// topologies.
  mlir::LogicalResult verifyScopeReferences();

  /// Verifies that an omitted charge decay (-1 in a normalized delay triple) is
  /// only on a net whose effective component is a trireg.
  mlir::LogicalResult verifyOmittedDecay();

  /// Verifies the executable functions' descriptors: a code unit of a matching
  /// entry kind for each defined non-root function and one function per code
  /// unit, whole persistent snapshot and design or static storage references,
  /// descriptor bindings that name compatible storages, nets and drivers, and
  /// capture arguments of compatible descriptors.
  mlir::LogicalResult verifyFunctionDescriptors();

  // A check several phases share.
  /// Verifies the declarations `semantic` and its children reference: a typedef
  /// alias names a typedef typespec, a virtual interface the typespec of its
  /// interface and modport, and a class a class-definition identity anchor.
  /// Errors are emitted on `owner`.
  mlir::LogicalResult verifyTypeReferences(mlir::Operation *owner,
                                           VPITypeSemanticsAttr semantic);

  SimDesignOp design;

  // One cached table for the whole verification. The uncached lookups
  // rescan this design's block per call, which is quadratic across classes.
  mlir::SymbolTableCollection symbolTable;

  // The design's declarations by kind and id, from one pass over its body.
  llvm::DenseSet<uint64_t> scopeIds, coverageScopeIds, codeUnitIds,
      statementIds, statementSiteIds, storageIds, netIds, driverIds, portIds,
      connectionIds, covergroupIds, classIds, vpiAnchorIds, vpiNetIdentityIds,
      typespecIds, nettypeIds, enumConstIds, vpiCallIds;
  llvm::DenseMap<uint64_t, SimScopeDeclOp> scopes;
  llvm::DenseMap<uint64_t, SimCodeUnitDeclOp> codeUnits;
  llvm::DenseMap<uint64_t, SimStatementDeclOp> statements;
  llvm::DenseMap<uint64_t, SimVPIObjectAnchorOp> vpiAnchorsById;
  llvm::DenseMap<uint64_t, SimStorageDeclOp> storagesById;
  llvm::DenseMap<uint64_t, SimNetDeclOp> snapshotNetsById;
  llvm::SmallVector<SimStatementDeclOp> statementInventory;
  llvm::SmallVector<SimStatementSiteDeclOp> statementSites;
  llvm::SmallVector<SimVPIThreadOriginBindingOp> threadOrigins;
  llvm::SmallVector<SimVPICodeUnitScopeBindingOp> codeUnitScopes;
  llvm::SmallVector<SimVPIInitializerBindingOp> initializerBindings;
  llvm::SmallVector<SimVPICallDeclOp> vpiCalls;
  llvm::SmallVector<SimVPILocalDeclOp> vpiLocals;
  llvm::SmallVector<SimVPIStaticLocalBindingOp> staticLocals;
  llvm::SmallVector<SimVPIForeachDeclOp> foreachDeclarations;
  llvm::DenseMap<mlir::Attribute, SimVPIClassCallDispatchOp>
      vpiClassDispatchCalls;
  llvm::SmallVector<SimVPIStatementRelationDeclOp> statementRelations;
  llvm::SmallVector<SimVPIRelationDeclOp> vpiRelations;
  llvm::SmallVector<SimVPIDefinitionMemberDeclOp> definitionMembers;
  llvm::SmallVector<SimVPIDefinitionSpecializationDeclOp>
      definitionSpecializations;
  llvm::SmallVector<SimVPIDefinitionMemberSpecializationOp>
      definitionMemberSpecializations;
  llvm::SmallVector<SimVPIDefinitionMemberInstanceBindingOp>
      definitionMemberInstanceBindings;
  llvm::SmallVector<SimVPIDefinitionMemberInstanceRelationOp>
      definitionMemberInstanceRelations;
  llvm::DenseMap<uint64_t, SimVPINetIdentityDeclOp> vpiNetIdentitiesById;
  llvm::SmallVector<SimVPINetIdentityDeclOp> vpiNetIdentities;
  llvm::SmallVector<SimVPIObjectAnchorOp> vpiAnchors;
  llvm::SmallVector<SimVPINettypeDeclOp> nettypes;
  llvm::SmallVector<SimVPITypespecDeclOp> typespecs;
  llvm::SmallVector<SimVPIUnresolvedTypeAliasDeclOp> unresolvedAliases;
  llvm::SmallVector<SimVPILexicalClassTypespecDeclOp> lexicalClassTypes;
  llvm::SmallVector<SimVPIClassExtendsDeclOp> lexicalExtends;
  llvm::SmallVector<SimVPIClassParameterAssignDeclOp> lexicalClassAssignments;
  llvm::SmallVector<SimVPIClassMemberDeclOp> classMembers;
  llvm::SmallVector<SimVPIEnumConstDeclOp> enumConstants;
  llvm::DenseMap<uint64_t, SimVPIEnumConstDeclOp> enumConstantsById;
  llvm::SmallVector<SimStorageDeclOp> storages;
  llvm::DenseMap<uint64_t, mlir::Type> storageTypes, netTypes, driverTypes;
  llvm::DenseMap<uint64_t, SimNetDeclOp> nets;
  llvm::DenseMap<uint64_t, SimPortDeclOp> portsById;
  llvm::DenseMap<uint64_t, NetResolutionKind> netResolutions;
  llvm::SmallVector<SimNetConnectDeclOp> netConnections;
  llvm::StringMap<SimClassDeclOp> classes;
  llvm::SmallVector<SimFuncOp> functions;
  bool sawRoot = false;

  // Each definition's members by ordinal, and each specialized member's
  // effective type by specialization and member.
  llvm::DenseMap<mlir::Attribute,
                 llvm::DenseMap<uint64_t, SimVPIDefinitionMemberDeclOp>>
      definitionMemberOrdinals;
  llvm::DenseMap<std::pair<mlir::Attribute, mlir::Attribute>,
                 VPITypeSemanticsAttr>
      specializedMemberTypes;

  // The definition member instance bindings by scope ID and member.
  llvm::DenseMap<std::pair<uint64_t, mlir::Attribute>,
                 SimVPIDefinitionMemberInstanceBindingOp>
      instanceMemberBindings;

  // The target port ID and inverse selector of each reference connection.
  llvm::DenseSet<std::pair<uint64_t, uint32_t>> memberRelationInverseKeys;

  // The anonymous enum typespecs by source type identity, the class identity
  // anchors and extends clauses by class, and the class specializations'
  // symbols.
  llvm::DenseMap<uint64_t, SimVPITypespecDeclOp> anonymousEnumTypespecs;
  llvm::DenseMap<mlir::Attribute, SimVPIObjectAnchorOp> classVPIIdentities;
  llvm::DenseMap<mlir::Attribute, SimVPIClassExtendsDeclOp> classExtendsByOwner;
  llvm::SmallDenseSet<mlir::Attribute, 8> classSpecializations;

  // The code units and storages of the initializer bindings.
  llvm::DenseSet<uint64_t> initializerUnits, initializedStorages;

  // General relations describe immutable, non-containment graph edges. Their
  // exact endpoint kinds are derived from inventory declarations so stale or
  // hand-authored metadata cannot smuggle a mismatched kind into the image.
  struct GeneralRelation {
    uint64_t sourceIdentity;
    uint64_t targetIdentity;
    uint32_t sourceTag;
    uint64_t sourceId;
    uint32_t selector;
    uint32_t mode;
    uint64_t ordinal;
    uint32_t targetTag;
    uint64_t targetId;
    bool sharedDeclarationSlot;
    SimVPIRelationDeclOp relation;
  };

  // The general relations, the positions of the design's declarations in its
  // body, and each net identity's vpiSimNet relation.
  llvm::DenseMap<mlir::Operation *, uint64_t> declarationIds;
  llvm::SmallVector<GeneralRelation> generalRelations;
  llvm::DenseMap<uint64_t, GeneralRelation *> identitySimNets;
};

} // namespace talos::sim

#endif // TALOS_LIB_DIALECT_SIMULATION_SIMULATIONDESIGNVERIFIER_H
