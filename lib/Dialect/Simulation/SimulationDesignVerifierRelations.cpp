//===- SimulationDesignVerifierRelations.cpp - VPI relations --------------===//
//
// DesignVerifier's phases for the VPI relations: net identities, the general
// relations, the source expressions they describe, and net identities'
// vpiSimNet relations.
//
//===----------------------------------------------------------------------===//

#include "SimulationDesignVerifier.h"

#include "SimulationVerifiers.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"

#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"

#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::sim {

LogicalResult DesignVerifier::verifyNetIdentities() {
  llvm::StringMap<Operation *> declaredNetNames;
  for (auto [id, net] : nets)
    if (auto hierarchy = net.getHierarchicalName())
      declaredNetNames.try_emplace(*hierarchy, net);
  for (SimVPINetIdentityDeclOp identity : vpiNetIdentities) {
    if (!scopeIds.count(identity.getScopeId()))
      return identity.emitOpError("references an unknown scope ID");
    auto backing = nets.find(identity.getBackingNetId());
    if (backing == nets.end())
      return identity.emitOpError("references an unknown backing net ID");
    std::optional<uint64_t> backingWidth =
        getElementStorageSpan(backing->second.getType());
    std::optional<uint64_t> identityWidth =
        getElementStorageSpan(identity.getType());
    if (!backingWidth || !identityWidth || *backingWidth != *identityWidth)
      return identity.emitOpError(
          "net identity width does not match its backing net");
    auto [sameName, inserted] =
        declaredNetNames.try_emplace(identity.getHierarchicalName(), identity);
    if (!inserted)
      return identity.emitOpError()
             << "duplicates declared net hierarchy owned by "
             << sameName->second->getName();
  }
  return success();
}

LogicalResult DesignVerifier::verifyGeneralRelations() {
  // Resolve aliases to the same inventory declaration before grouping. Stable
  // block-order IDs avoid pointer ordering and preserve deterministic
  // diagnostics.
  DenseMap<uint64_t, uint32_t> anchoredNetKinds;
  for (SimVPIObjectAnchorOp anchor : vpiAnchors)
    if (auto backing = anchor.getBackingAttr();
        backing && backing.getKind() == VPIObjectBackingKind::Net)
      anchoredNetKinds[backing.getId().getValue().getZExtValue()] =
          anchor.getVpiKind();
  for (auto [index, operation] : llvm::enumerate(design.getBody().front()))
    declarationIds[&operation] = index;
  auto canonicalDeclaration = [&](Operation *operation) -> Operation * {
    if (auto call = dyn_cast<SimVPICallDeclOp>(operation))
      if (auto statement = call.getStatementId())
        return statements.lookup(*statement);
    auto anchor = dyn_cast<SimVPIObjectAnchorOp>(operation);
    if (!anchor || !anchor.getBackingAttr())
      return operation;
    auto backing = anchor.getBackingAttr();
    if (backing.getKind() == VPIObjectBackingKind::Class)
      return operation;
    uint64_t id = backing.getId().getValue().getZExtValue();
    switch (backing.getKind()) {
    case VPIObjectBackingKind::Scope:
      return scopes.lookup(id);
    case VPIObjectBackingKind::CodeUnit:
      return codeUnits.lookup(id);
    case VPIObjectBackingKind::Storage:
      return storagesById.lookup(id);
    case VPIObjectBackingKind::Net:
      return nets.lookup(id);
    case VPIObjectBackingKind::Class:
      llvm_unreachable("class anchor handled above");
    }
    llvm_unreachable("unknown backing kind");
  };
  DenseMap<Attribute, uint64_t> contextualDeclarationIds;
  uint64_t nextContextualDeclarationId = declarationIds.size();
  generalRelations.reserve(vpiRelations.size());
  DenseSet<uint64_t> generatedNetDeclarations;
  DenseMap<uint64_t, uint64_t> attributeOwners, attributeParents;
  struct SpecifyRoles {
    unsigned inputs = 0, outputs = 0, data = 0, edge = 0;
  };
  DenseMap<uint64_t, SpecifyRoles> specifyRoles;
  DenseSet<uint64_t> termInventories, termBacklinks;
  auto pathProperty = [](Operation *anchor, uint32_t selector) {
    if (auto properties = reflectionProperties(anchor))
      for (auto property :
           properties.getProperties().getAsRange<VPIPropertyAttr>())
        if (property.getSelector().getInt() == selector) {
          if (auto integer = dyn_cast<IntegerAttr>(property.getValue()))
            return uint32_t(integer.getUInt());
          if (auto flag = dyn_cast<BoolAttr>(property.getValue()))
            return uint32_t(flag.getValue());
        }
    return 0u;
  };
  for (SimVPIRelationDeclOp relation : vpiRelations) {
    auto resolveKind =
        [&](VPIObjectRefAttr reference, StringRef endpoint, uint64_t &identity,
            Operation **physical = nullptr) -> FailureOr<uint32_t> {
      uint64_t id =
          reference.getId() ? reference.getId().getValue().getZExtValue() : 0;
      Operation *declaration = nullptr;
      auto missing = [&]() -> FailureOr<uint32_t> {
        relation.emitOpError()
            << "references an unknown " << endpoint << " "
            << stringifyVPIObjectRefKind(reference.getKind()) << " ID " << id;
        return failure();
      };
      uint32_t kind = 0;
      switch (reference.getKind()) {
      case VPIObjectRefKind::Statement: {
        auto found = statements.find(id);
        if (found == statements.end())
          return missing();
        kind = found->second.getVpiKind();
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::CodeUnit: {
        auto found = codeUnits.find(id);
        if (found == codeUnits.end())
          return missing();
        kind = vpiKindForCodeUnit(found->second);
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::Storage: {
        auto found = storagesById.find(id);
        if (found == storagesById.end())
          return missing();
        kind = vpiKindForStorage(found->second.getVpiTypeAttr());
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::Net: {
        auto found = nets.find(id);
        if (found == nets.end())
          return missing();
        auto anchored = anchoredNetKinds.find(id);
        kind = anchored != anchoredNetKinds.end()
                   ? anchored->second
                   : vpiKindForNet(found->second.getVpiTypeAttr());
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::NetIdentity: {
        auto found = vpiNetIdentitiesById.find(id);
        if (found == vpiNetIdentitiesById.end())
          return missing();
        kind = vpiKindForNet(found->second.getVpiTypeAttr());
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::EnumConstant: {
        auto found = enumConstantsById.find(id);
        if (found == enumConstantsById.end())
          return missing();
        kind = uint32_t(reflection::VPIObjectKind::EnumConst);
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::Port: {
        auto found = portsById.find(id);
        if (found == portsById.end())
          return missing();
        kind = static_cast<uint32_t>(reflection::VPIObjectKind::Port);
        declaration = found->second;
        break;
      }
      case VPIObjectRefKind::DefinitionMember: {
        auto member =
            symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
                relation, reference.getSymbol());
        declaration = member;
        kind = member.getVpiKind();
        break;
      }
      case VPIObjectRefKind::Symbol: {
        declaration = symbolTable.lookupNearestSymbolFrom(
            relation, reference.getSymbol());
        // SymbolUserOpInterface validates the declaration category first.
        if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(declaration))
          kind = anchor.getVpiKind();
        else if (auto call = dyn_cast<SimVPICallDeclOp>(declaration))
          kind = call.getVpiKind();
        else if (auto expression =
                     dyn_cast<SimVPIExpressionDeclOp>(declaration))
          kind = expression.getVpiKind();
        else if (auto member =
                     dyn_cast<SimVPIDefinitionMemberDeclOp>(declaration))
          kind = member.getVpiKind();
        else if (auto typespec = dyn_cast<SimVPITypespecDeclOp>(declaration))
          kind = vpiKindForTypespec(typespec.getTargetType()).value_or(0);
        else if (isa<SimVPILexicalClassTypespecDeclOp>(declaration))
          kind =
              static_cast<uint32_t>(reflection::VPIObjectKind::ClassTypespec);
        else if (isa<SimVPIClassExtendsDeclOp>(declaration))
          kind = static_cast<uint32_t>(reflection::VPIObjectKind::Extends);
        else if (isa<SimVPIClassParameterAssignDeclOp>(declaration))
          kind = static_cast<uint32_t>(reflection::VPIObjectKind::ParamAssign);
        else if (isa<SimVPIUnresolvedTypeAliasDeclOp>(declaration))
          kind =
              static_cast<uint32_t>(reflection::VPIObjectKind::TypeParameter);
        else if (isa<SimVPINettypeDeclOp>(declaration))
          kind = static_cast<uint32_t>(reflection::VPIObjectKind::NettypeDecl);
        else if (auto member = dyn_cast<SimVPIClassMemberDeclOp>(declaration))
          kind = vpiKindForClassMember(member.getVpiType());
        else if (auto local = dyn_cast<SimVPILocalDeclOp>(declaration))
          kind = vpiKindForClassMember(local.getVpiType());
        break;
      }
      }
      const auto *object = reflection::findVPIObjectKind(kind);
      if (!kind || !object ||
          object->role != reflection::VPIObjectRole::Concrete) {
        relation.emitOpError()
            << endpoint << " " << stringifyVPIObjectRefKind(reference.getKind())
            << " ID " << id << " is not VPI-visible";
        return failure();
      }
      if (reference.getKind() == VPIObjectRefKind::DefinitionMember) {
        auto [entry, inserted] = contextualDeclarationIds.try_emplace(
            reference, nextContextualDeclarationId);
        if (inserted)
          ++nextContextualDeclarationId;
        identity = entry->second;
      } else {
        auto *canonical = canonicalDeclaration(declaration);
        identity = declarationIds.lookup(canonical);
        if (physical)
          *physical = canonical;
      }
      return kind;
    };

    uint64_t sourceIdentity = 0, targetIdentity = 0;
    Operation *physicalSource = nullptr;
    FailureOr<uint32_t> sourceKind = resolveKind(
        relation.getSource(), "source", sourceIdentity, &physicalSource);
    if (failed(sourceKind))
      return failure();
    if (relation.getSelector() ==
        uint32_t(reflection::VPIRelationKind::ImportRel))
      if (auto statement =
              dyn_cast_if_present<SimStatementDeclOp>(physicalSource);
          statement && !statement.getIsScope().value_or(false))
        return relation.emitOpError(
            "statement imports require a lexical scope");
    FailureOr<uint32_t> targetKind =
        resolveKind(relation.getTarget(), "target", targetIdentity);
    if (failed(targetKind))
      return failure();
    if (relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::InstanceRel) &&
        reflection::vpiObjectSetContains(
            reflection::VPIObjectSetID::TaskFunctionDeclObjects, *sourceKind))
      return relation.emitOpError(
          "task/function instance is derived from its lexical scope");
    auto mode = static_cast<reflection::VPITraversalMode>(
        static_cast<uint32_t>(relation.getMode()));
    auto symbolDeclaration = [&](VPIObjectRefAttr reference) -> Operation * {
      return reference.getKind() == VPIObjectRefKind::Symbol
                 ? symbolTable.lookupNearestSymbolFrom(relation,
                                                       reference.getSymbol())
                 : nullptr;
    };
    if (relation.getSelector() ==
        uint32_t(reflection::VPIObjectKind::Attribute)) {
      auto target = dyn_cast_if_present<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getTarget()));
      if (!physicalSource)
        return relation.emitOpError("attribute requires an exact owner");
      auto scope =
          llvm::TypeSwitch<Operation *, std::optional<uint64_t>>(physicalSource)
              .Case<SimScopeDeclOp>([](auto op) { return op.getId(); })
              .Case<SimStatementDeclOp, SimStorageDeclOp, SimNetDeclOp,
                    SimCodeUnitDeclOp, SimPortDeclOp, SimVPILocalDeclOp,
                    SimVPINetIdentityDeclOp, SimVPIClassMemberDeclOp,
                    SimVPICallDeclOp>([](auto op) { return op.getScopeId(); })
              .Case<SimVPIObjectAnchorOp>(
                  [](auto op) { return op.getEnclosingScopeId(); })
              .Case<SimVPIExpressionDeclOp>(
                  [](auto op) -> std::optional<uint64_t> {
                    return op.getDefinitionAttr() ? std::nullopt
                                                  : op.getScopeId();
                  })
              .Default([](Operation *) { return std::nullopt; });
      if (!target ||
          *targetKind != uint32_t(reflection::VPIObjectKind::Attribute) ||
          !scope || *scope != target.getEnclosingScopeId() ||
          relation.getOrdinal() != target.getOwnerOrdinal() ||
          !attributeOwners.try_emplace(targetIdentity, sourceIdentity).second)
        return relation.emitOpError("attribute requires one exact owner");
    }
    if (*sourceKind == uint32_t(reflection::VPIObjectKind::Attribute) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ParentRel) &&
        !attributeParents.try_emplace(sourceIdentity, targetIdentity).second)
      return relation.emitOpError("attribute requires one exact parent");
    if (isa_and_nonnull<SimVPILexicalClassTypespecDeclOp,
                        SimVPIClassExtendsDeclOp,
                        SimVPIClassParameterAssignDeclOp>(
            symbolDeclaration(relation.getSource())))
      return relation.emitOpError("source inheritance relations are supplied "
                                  "by their typed declarations");
    if (isa_and_nonnull<SimVPILexicalClassTypespecDeclOp,
                        SimVPIClassExtendsDeclOp,
                        SimVPIClassParameterAssignDeclOp>(
            symbolDeclaration(relation.getTarget())))
      return relation.emitOpError("source inheritance objects are reached "
                                  "through their typed declarations");
    if (relation.getSource().getKind() == VPIObjectRefKind::Symbol &&
        classExtendsByOwner.contains(relation.getSource().getSymbol()) &&
        relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::ExtendsRel))
      return relation.emitOpError("duplicates a class extends occurrence");
    if (relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel) &&
        relation.getSource().getKind() == VPIObjectRefKind::Symbol &&
        llvm::any_of(lexicalClassAssignments,
                     [&](auto assignment) {
                       return assignment.getParameterAttr() ==
                              relation.getSource().getSymbol();
                     }) &&
        !isa_and_nonnull<SimVPIObjectAnchorOp, SimVPITypespecDeclOp,
                         SimVPIUnresolvedTypeAliasDeclOp>(
            symbolDeclaration(relation.getTarget())))
      return relation.emitOpError("original base parameter default must retain "
                                  "a symbolic source expression or type");
    if (isa_and_nonnull<SimVPIUnresolvedTypeAliasDeclOp>(
            symbolDeclaration(relation.getSource())))
      return relation.emitOpError(
          "unresolved typedef relations are supplied by its declaration");
    if (isa_and_nonnull<SimVPIUnresolvedTypeAliasDeclOp>(
            symbolDeclaration(relation.getTarget())) &&
        relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIObjectKind::Parameter) &&
        mode == reflection::VPITraversalMode::Iterate)
      return relation.emitOpError(
          "unresolved typedef is not a parameter declaration");
    if (*sourceKind ==
            static_cast<uint32_t>(reflection::VPIObjectKind::ClassTypespec) &&
        relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIObjectKind::Parameter) &&
        mode == reflection::VPITraversalMode::Iterate)
      return relation.emitOpError(
          "class parameter inventory is supplied by exact declaration owners");
    const auto *edge =
        reflection::findVPITraversal(*sourceKind, relation.getSelector(), mode);
    bool declaredNetConnection =
        relation.getSource().getKind() == VPIObjectRefKind::Port &&
        relation.getTarget().getKind() == VPIObjectRefKind::NetIdentity &&
        relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::LowConnRel) &&
        mode == reflection::VPITraversalMode::Handle;
    bool packageNetInventory =
        *sourceKind == uint32_t(reflection::VPIObjectKind::Package) &&
        (relation.getTarget().getKind() == VPIObjectRefKind::Net ||
         relation.getTarget().getKind() == VPIObjectRefKind::NetIdentity) &&
        (relation.getSelector() == uint32_t(reflection::VPIObjectKind::Net) ||
         relation.getSelector() ==
             uint32_t(reflection::VPIObjectKind::NetArray)) &&
        mode == reflection::VPITraversalMode::Iterate;
    bool letFormalSlot = reflection::isVPILetFormalSlot(
        *sourceKind, relation.getSelector(),
        mode == reflection::VPITraversalMode::Iterate, *targetKind);
    if (letFormalSlot) {
      using Kind = reflection::VPIObjectKind;
      auto target = dyn_cast_if_present<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getTarget()));
      if (auto source = dyn_cast_if_present<SimVPIObjectAnchorOp>(
              symbolDeclaration(relation.getSource()))) {
        auto declaration = source;
        bool defaulted = source.getVpiKind() == uint32_t(Kind::SeqFormalDecl);
        if (defaulted && source.getParentAttr())
          declaration = dyn_cast_if_present<SimVPIObjectAnchorOp>(
              symbolDeclaration(VPIObjectRefAttr::get(design.getContext(),
                                                      source.getParentAttr())));
        letFormalSlot =
            declaration && target &&
            declaration.getVpiKind() == uint32_t(Kind::LetDecl) &&
            target.getParentAttr() == FlatSymbolRefAttr::get(declaration) &&
            (!defaulted || target.getOwnerOrdinal() < source.getOwnerOrdinal());
      } else {
        auto expression = dyn_cast_if_present<SimVPIExpressionDeclOp>(
            symbolDeclaration(relation.getSource()));
        letFormalSlot =
            target && expression && expression.getSourceOnly() &&
            expression.getSourceFlags() == reflection::expressionLetTemplate;
      }
    }
    bool assertionFormalSlot = reflection::isVPIAssertionFormalOperandSlot(
        *sourceKind, relation.getSelector(),
        mode == reflection::VPITraversalMode::Iterate, *targetKind);
    if (assertionFormalSlot) {
      using Kind = reflection::VPIObjectKind;
      auto *target = symbolDeclaration(relation.getTarget());
      auto *owner = symbolDeclaration(relation.getSource());
      if (auto projection =
              dyn_cast_if_present<SimVPIExpressionDeclOp>(target)) {
        // The expression graph verifies the projection's subject and owner.
        assertionFormalSlot = bool(projection.getMatchedSubjectAttr());
      } else if (auto anchor =
                     dyn_cast_if_present<SimVPIObjectAnchorOp>(owner)) {
        auto declaration = anchor;
        auto formal = dyn_cast_if_present<SimVPIObjectAnchorOp>(target);
        if (anchor.getVpiKind() == uint32_t(Kind::PropertySpec))
          declaration =
              anchor.getParentAttr()
                  ? dyn_cast_if_present<SimVPIObjectAnchorOp>(
                        symbolDeclaration(VPIObjectRefAttr::get(
                            design.getContext(), anchor.getParentAttr())))
                  : SimVPIObjectAnchorOp{};
        assertionFormalSlot =
            declaration && formal &&
            (declaration.getVpiKind() == uint32_t(Kind::PropertyDecl) ||
             declaration.getVpiKind() == uint32_t(Kind::SequenceDecl)) &&
            formal.getParentAttr() == FlatSymbolRefAttr::get(declaration);
        if (assertionFormalSlot) {
          using Rel = reflection::VPIRelationKind;
          auto selector = relation.getSelector();
          auto type = formal.getVpiTypeAttr();
          if (type && ((selector == uint32_t(Rel::DisableConditionRel) &&
                        type.getKind() == VPITypeKind::Sequence) ||
                       ((selector == uint32_t(Rel::DisableConditionRel) ||
                         selector == uint32_t(Rel::ClockingEventRel)) &&
                        type.getKind() == VPITypeKind::Property)))
            assertionFormalSlot = false;
        }
      } else {
        // Nested operand ownership is checked with the expression graph.
        assertionFormalSlot = isa_and_nonnull<SimVPIObjectAnchorOp>(target) &&
                              isa_and_nonnull<SimVPIExpressionDeclOp>(owner);
      }
    }
    bool formalMatchItem = false;
    if (reflection::isVPIFormalMatchItemSlot(
            *sourceKind, relation.getSelector(),
            mode == reflection::VPITraversalMode::Iterate, *targetKind))
      if (auto projection = dyn_cast_if_present<SimVPIExpressionDeclOp>(
              symbolDeclaration(relation.getSource())))
        formalMatchItem = bool(projection.getMatchedSubjectAttr());
    auto sourceAnchor = dyn_cast_if_present<SimVPIObjectAnchorOp>(
        symbolDeclaration(relation.getSource()));
    bool staticMemberExpression = sourceAnchor && !sourceAnchor.getBackingAttr() &&
        edge && edge->automaticRelation ==
                    reflection::VPIAutomaticRelation::DefinitionMemberExpr;
    if (!formalMatchItem &&
        (!edge || edge->statementContainment ||
         (edge->automaticRelation != reflection::VPIAutomaticRelation::None &&
          !staticMemberExpression &&
          !(declaredNetConnection &&
            edge->automaticRelation ==
                reflection::VPIAutomaticRelation::DirectPortConnection) &&
          !(packageNetInventory &&
            edge->automaticRelation ==
                reflection::VPIAutomaticRelation::DirectChild)) ||
         !(reflection::vpiObjectSetContains(edge->targets, *targetKind) ||
           letFormalSlot || assertionFormalSlot)))
      return relation.emitOpError(
          "is not a legal non-containment traversal in the generated VPI "
          "model");

    using Kind = reflection::VPIObjectKind;
    using Rel = reflection::VPIRelationKind;
    auto selector = relation.getSelector();
    if (*sourceKind == uint32_t(Kind::ModPath)) {
      bool input = selector == uint32_t(Rel::ModPathInRel);
      bool output = selector == uint32_t(Rel::ModPathOutRel);
      if (input || output || selector == uint32_t(Rel::ModDataPathInRel)) {
        auto *term = symbolDeclaration(relation.getTarget());
        if (!term || !termInventories.insert(targetIdentity).second ||
            pathProperty(term, 20) != (output ? 2u : 1u))
          return relation.emitOpError("path term must have one exact role");
        auto &roles = specifyRoles[sourceIdentity];
        uint32_t edge = pathProperty(term, 36);
        if (input) {
          if (roles.inputs && roles.edge != edge)
            return relation.emitOpError("specify path input edges must agree");
          roles.edge = edge;
          ++roles.inputs;
        } else {
          if (edge)
            return relation.emitOpError("only specify inputs carry an edge");
          if (output)
            ++roles.outputs;
          else
            ++roles.data;
        }
      }
      if (selector == uint32_t(Rel::ConditionRel) &&
          pathProperty(symbolDeclaration(relation.getSource()), 71))
        return relation.emitOpError("ifnone specify path has no condition");
      if (selector == uint32_t(Rel::DelayRel) &&
          !reflection::isVPIConstantDeclaration(*targetKind) &&
          !isa_and_nonnull<SimVPIExpressionDeclOp>(
              symbolDeclaration(relation.getTarget())))
        return relation.emitOpError(
            "specify path delay must denote a constant expression");
      if (selector == uint32_t(Rel::DelayRel) &&
          *targetKind == uint32_t(Kind::SpecParam)) {
        auto source = dyn_cast_if_present<SimVPIObjectAnchorOp>(
            symbolDeclaration(relation.getSource()));
        auto target = dyn_cast_if_present<SimVPIObjectAnchorOp>(
            symbolDeclaration(relation.getTarget()));
        if (!source || !target ||
            source.getEnclosingScopeId() != target.getEnclosingScopeId() ||
            !target.getVpiTypeAttr() ||
            target.getVpiTypeAttr().getKind() == VPITypeKind::String)
          return relation.emitOpError("specify path delay requires a numeric "
                                      "specparam in its instance");
      }
    }
    if (*sourceKind == uint32_t(Kind::PathTerm) &&
        selector == uint32_t(Kind::ModPath))
      termBacklinks.insert(sourceIdentity);
    if (relation.getSelector() == uint32_t(Kind::ClockingIODecl))
      return relation.emitOpError(
          "clocking IO inventory is supplied by lexical owners");
    if (relation.getSelector() ==
        uint32_t(reflection::VPIRelationKind::GlobalClockingRel)) {
      auto owner = dyn_cast_if_present<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getSource()));
      auto clock = dyn_cast_if_present<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getTarget()));
      if (!owner || !owner.getBackingAttr() ||
          owner.getBackingAttr().getKind() != VPIObjectBackingKind::Scope ||
          !clock || clock.getParentAttr() != FlatSymbolRefAttr::get(owner) ||
          clock.getEnclosingScopeId() != owner.getEnclosingScopeId())
        return relation.emitOpError("global clocking requires a block declared "
                                    "directly in the instance");
    }
    if (*sourceKind == uint32_t(Kind::ClockingBlock) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ClockingEventRel) &&
        !isa_and_nonnull<SimVPIExpressionDeclOp>(
            symbolDeclaration(relation.getTarget())))
      return relation.emitOpError(
          "clocking block requires a declarative event control");
    if (relation.getSelector() == uint32_t(Rel::DelayRel) &&
        reflection::isVPIPrimitiveDelayOwner(*sourceKind) &&
        !reflection::isVPIConstantDeclaration(*targetKind) &&
        !isa_and_nonnull<SimVPIExpressionDeclOp>(
            symbolDeclaration(relation.getTarget())))
      return relation.emitOpError(
          "primitive delay must denote a constant expression");
    if (reflection::isVPIClockingSkewSlot(*sourceKind,
                                          relation.getSelector())) {
      auto target = dyn_cast_if_present<SimVPIExpressionDeclOp>(
          symbolDeclaration(relation.getTarget()));
      if (reflection::vpiSkewUsesDelayControl(*sourceKind,
                                              relation.getSelector())
              ? !target
              : (!target && !reflection::isVPIConstantDeclaration(*targetKind)))
        return relation.emitOpError(
            "clocking skew requires a declarative constant delay");
      if (*sourceKind == uint32_t(Kind::ClockingIODecl)) {
        auto properties =
            reflectionProperties(symbolDeclaration(relation.getSource()));
        uint32_t direction = 0;
        if (properties)
          for (auto attribute : properties.getProperties()) {
            auto property = cast<VPIPropertyAttr>(attribute);
            if (property.getSelector().getInt() == 20)
              direction = cast<IntegerAttr>(property.getValue()).getInt();
          }
        uint32_t required =
            relation.getSelector() ==
                    uint32_t(reflection::VPIRelationKind::InputSkewRel)
                ? 1
                : 2;
        if (!(direction & required))
          return relation.emitOpError(
              "clocking skew disagrees with IO direction");
      }
    }
    if (*sourceKind == uint32_t(Kind::Operation) &&
        *targetKind == uint32_t(Kind::NamedEvent) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::OperandRel) &&
        !isa_and_nonnull<SimVPIExpressionDeclOp>(
            symbolDeclaration(relation.getSource())))
      return relation.emitOpError(
          "named event operands require a compact event operation");
    if (relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::VariablesRel) &&
        (*sourceKind == uint32_t(Kind::PropertyDecl) ||
         *sourceKind == uint32_t(Kind::SequenceDecl) ||
         isVPIAssertionLocal(dyn_cast_or_null<SimVPIObjectAnchorOp>(
             symbolDeclaration(relation.getTarget())))))
      return relation.emitOpError(
          "assertion local inventory is supplied by lexical owners");
    if (*sourceKind == uint32_t(Kind::SeqFormalDecl) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ExprRel))
      if (auto properties =
              reflectionProperties(symbolDeclaration(relation.getSource())))
        for (Attribute attribute : properties.getProperties()) {
          auto property = cast<VPIPropertyAttr>(attribute);
          if (property.getSelector().getInt() == 20 &&
              !reflection::vpiAssertionFormalAllowsDefault(
                  cast<IntegerAttr>(property.getValue()).getInt()))
            return relation.emitOpError(
                "only input or nonlocal sequence formals can have defaults");
        }
    if (*sourceKind == static_cast<uint32_t>(Kind::GenScope) &&
        mode == reflection::VPITraversalMode::Iterate &&
        (relation.getSelector() == static_cast<uint32_t>(Kind::Net) ||
         relation.getSelector() == static_cast<uint32_t>(Kind::NetArray))) {
      auto owner = dyn_cast_or_null<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getSource()));
      auto target = relation.getTarget();
      uint64_t scope = UINT64_MAX;
      if (target.getKind() == VPIObjectRefKind::Net)
        scope = nets.lookup(target.getId().getInt()).getScopeId();
      else if (target.getKind() == VPIObjectRefKind::NetIdentity)
        scope =
            vpiNetIdentitiesById.lookup(target.getId().getInt()).getScopeId();
      if (!owner || scope != owner.getEnclosingScopeId() ||
          !generatedNetDeclarations.insert(targetIdentity).second)
        return relation.emitOpError(
            "generated net requires one lexical owner in the same instance");
    }

    if (relation.getSelector() ==
        uint32_t(reflection::VPIRelationKind::ReturnRel)) {
      auto anchor = dyn_cast_or_null<SimVPIObjectAnchorOp>(
          symbolDeclaration(relation.getSource()));
      auto backing = anchor ? anchor.getBackingAttr() : VPIObjectBackingAttr{};
      auto unit = backing && backing.getKind() == VPIObjectBackingKind::CodeUnit
                      ? codeUnits.lookup(backing.getId().getInt())
                      : SimCodeUnitDeclOp{};
      bool exact = unit && !unit.getInternal() &&
                   unit.getCodeUnitKind() == EntryKind::Function;
      if (auto properties =
              unit ? reflectionProperties(unit) : VPIPropertySetAttr{})
        for (Attribute property : properties.getProperties())
          exact &= cast<VPIPropertyAttr>(property).getSelector().getInt() != 4;
      if (!exact)
        return relation.emitOpError(
            "Return requires a nonvoid public function owner");
      StringRef name;
      if (auto local = dyn_cast_or_null<SimVPILocalDeclOp>(
              symbolDeclaration(relation.getTarget()))) {
        exact &= local.getCodeUnitId() == unit.getId() &&
                 !local.getStatementScopeIdAttr();
        name = local.getDebugName();
      } else if (relation.getTarget().getKind() == VPIObjectRefKind::Storage) {
        uint64_t id = relation.getTarget().getId().getInt();
        auto storage = storagesById.lookup(id);
        exact &= llvm::any_of(staticLocals, [&](auto binding) {
          return binding.getStorageId() == id &&
                 binding.getCodeUnitId() == unit.getId() &&
                 !binding.getStatementScopeIdAttr();
        });
        if (storage)
          name = storage.getDebugName().value_or("");
      } else
        exact = false;
      if (!exact || name.empty() || name != anchor.getDebugName())
        return relation.emitOpError(
            "Return requires the function's exact root-scope return variable");
    }

    auto numericId = [](VPIObjectRefAttr reference) {
      return reference.getId() ? reference.getId().getValue().getZExtValue()
                               : 0;
    };
    uint64_t sourceId = numericId(relation.getSource());
    uint64_t targetId = numericId(relation.getTarget());
    if (relation.getSource().getKind() == VPIObjectRefKind::Port &&
        memberRelationInverseKeys.contains(
            {sourceId, static_cast<uint32_t>(relation.getSelector())}))
      return relation.emitOpError(
          "port connection is already supplied by a synthetic RefObj");
    const auto *use = reflection::findVPITraversal(
        *targetKind, static_cast<uint32_t>(reflection::VPIRelationKind::UseRel),
        reflection::VPITraversalMode::Iterate);
    bool repeatedCaseDeclaration =
        *sourceKind ==
            static_cast<uint32_t>(reflection::VPIObjectKind::CaseItem) &&
        relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel) &&
        mode == reflection::VPITraversalMode::Iterate && use &&
        reflection::vpiObjectSetContains(
            use->targets,
            static_cast<uint32_t>(reflection::VPIObjectKind::Case));
    using ExpressionKind = reflection::VPIObjectKind;
    bool repeatedCallDeclaration =
        (*sourceKind == uint32_t(ExpressionKind::FuncCall) ||
         *sourceKind == uint32_t(ExpressionKind::TaskCall)) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ArgumentRel) &&
        mode == reflection::VPITraversalMode::Iterate && use &&
        reflection::vpiObjectSetContains(use->targets, *sourceKind);
    bool repeatedPropertyActual = false;
    bool assertionArguments =
        (*sourceKind == uint32_t(ExpressionKind::PropertyInst) ||
         *sourceKind == uint32_t(ExpressionKind::SequenceInst)) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ArgumentRel);
    bool propertyCaseLabels =
        *sourceKind == uint32_t(ExpressionKind::CasePropertyItem) &&
        relation.getSelector() ==
            uint32_t(reflection::VPIRelationKind::ExprRel);
    if ((assertionArguments || propertyCaseLabels) &&
        mode == reflection::VPITraversalMode::Iterate) {
      auto *targetDescriptor = reflection::findVPIObjectKind(*targetKind);
      constexpr auto declarationFamilies =
          reflection::vpiFamilyMask(reflection::VPIObjectFamily::Declaration) |
          reflection::vpiFamilyMask(reflection::VPIObjectFamily::Variable) |
          reflection::vpiFamilyMask(reflection::VPIObjectFamily::Net);
      repeatedPropertyActual =
          targetDescriptor &&
          ((targetDescriptor->families & declarationFamilies) ||
           *targetKind == uint32_t(ExpressionKind::NamedEvent));
    }
    bool repeatedCompactDeclaration =
        isa_and_nonnull<SimVPIExpressionDeclOp>(
            symbolDeclaration(relation.getSource())) &&
        ((*sourceKind == uint32_t(ExpressionKind::Operation) &&
          relation.getSelector() ==
              uint32_t(reflection::VPIRelationKind::OperandRel)) ||
         // Both indices of m[i][i] are the variable i (37.19).
         (*sourceKind == uint32_t(ExpressionKind::VarSelect) &&
          relation.getSelector() ==
              uint32_t(reflection::VPIRelationKind::IndexRel))) &&
        mode == reflection::VPITraversalMode::Iterate &&
        *targetKind != uint32_t(ExpressionKind::Constant) &&
        *targetKind != uint32_t(ExpressionKind::Operation) &&
        *targetKind != uint32_t(ExpressionKind::PartSelect) &&
        *targetKind != uint32_t(ExpressionKind::IndexedPartSelect);
    generalRelations.push_back(
        {sourceIdentity, targetIdentity,
         static_cast<uint32_t>(relation.getSource().getKind()), sourceId,
         static_cast<uint32_t>(relation.getSelector()),
         static_cast<uint32_t>(relation.getMode()), relation.getOrdinal(),
         static_cast<uint32_t>(relation.getTarget().getKind()), targetId,
         repeatedCaseDeclaration || repeatedCallDeclaration ||
             repeatedPropertyActual || repeatedCompactDeclaration ||
             (mode == reflection::VPITraversalMode::Iterate &&
              vpiIteratorHasSharedDeclarationSlots(*sourceKind,
                                                   relation.getSelector(),
                                                   *targetKind)),
         relation});
  }
  for (auto anchor : vpiAnchors) {
    using Kind = reflection::VPIObjectKind;
    uint64_t identity = declarationIds.lookup(anchor);
    if (anchor.getVpiKind() == uint32_t(Kind::ModPath)) {
      auto roles = specifyRoles.lookup(identity);
      if (!roles.inputs || !roles.outputs || roles.data > 1 ||
          (pathProperty(anchor, 37) == 2 &&
           (roles.inputs != 1 || roles.outputs != 1)) ||
          ((roles.data || roles.edge) && pathProperty(anchor, 71)) ||
          (!roles.data && pathProperty(anchor, 35) != 3))
        return anchor.emitOpError("invalid specify path terminal inventory");
    }
    if (anchor.getVpiKind() == uint32_t(Kind::PathTerm) &&
        (!termInventories.contains(identity) ||
         !termBacklinks.contains(identity)))
      return anchor.emitOpError(
          "path term requires an inventory role and a backlink to its path");
    if (anchor.getVpiKind() != uint32_t(Kind::Attribute))
      continue;
    auto owner = attributeOwners.find(identity);
    auto parent = attributeParents.find(identity);
    if (owner == attributeOwners.end() || parent == attributeParents.end() ||
        owner->second != parent->second)
      return anchor.emitOpError("attribute inventory and parent must agree");
  }
  llvm::sort(generalRelations,
             [](const GeneralRelation &left, const GeneralRelation &right) {
               return std::tie(left.sourceIdentity, left.selector, left.mode,
                               left.ordinal, left.targetIdentity) <
                      std::tie(right.sourceIdentity, right.selector, right.mode,
                               right.ordinal, right.targetIdentity);
             });
  auto sameGeneralGroup = [](const GeneralRelation &left,
                             const GeneralRelation &right) {
    return std::tie(left.sourceIdentity, left.selector, left.mode) ==
           std::tie(right.sourceIdentity, right.selector, right.mode);
  };
  constexpr uint32_t simNetSelector =
      static_cast<uint32_t>(reflection::VPIRelationKind::SimNetRel);
  for (size_t begin = 0; begin != generalRelations.size();) {
    size_t end = begin + 1;
    while (end != generalRelations.size() &&
           sameGeneralGroup(generalRelations[begin], generalRelations[end]))
      ++end;
    if (generalRelations[begin].mode ==
            static_cast<uint32_t>(VPIRelationMode::Handle) &&
        end - begin > 1)
      return generalRelations[end - 1].relation.emitOpError(
          "vpi_handle relation may expose at most one target");
    llvm::DenseSet<uint64_t> targets;
    for (size_t index = begin; index != end; ++index) {
      GeneralRelation &entry = generalRelations[index];
      // Repeated operands and case labels can name one declaration. Owned
      // Constant/Operation occurrences must still have distinct identities.
      if (!targets.insert(entry.targetIdentity).second &&
          !entry.sharedDeclarationSlot)
        return entry.relation.emitOpError(
            "duplicates a target in the same source, selector, and access "
            "mode");
      uint64_t expectedOrdinal = index - begin;
      if (entry.ordinal != expectedOrdinal)
        return entry.relation.emitOpError(
            entry.ordinal < expectedOrdinal
                ? "overlaps another target at the same source, selector, "
                  "mode, and ordinal"
                : "ordinals must be dense from zero for each source, "
                  "selector, and access mode");
      if (entry.sourceTag ==
              static_cast<uint32_t>(VPIObjectRefKind::NetIdentity) &&
          entry.selector == simNetSelector &&
          entry.mode == static_cast<uint32_t>(VPIRelationMode::Handle))
        identitySimNets[entry.sourceId] = &entry;
    }
    begin = end;
  }
  return success();
}

LogicalResult DesignVerifier::verifyExpressions() {
  // Original expressions contain owned Constant/Operation occurrences and
  // shared terminal Parameter declarations (37.28 and 37.58). Parameter leaves
  // retain declaration identity; their own Expr relation is not a child edge.
  DenseMap<uint64_t, SmallVector<GeneralRelation *>> expressionIncoming,
      expressionOutgoing;
  for (GeneralRelation &relation : generalRelations) {
    expressionOutgoing[relation.sourceIdentity].push_back(&relation);
    expressionIncoming[relation.targetIdentity].push_back(&relation);
  }
  using PropertyKind = reflection::VPIObjectKind;
  DenseMap<Attribute, size_t> formalCounts;
  for (auto anchor : vpiAnchors)
    if (anchor.getVpiKind() == uint32_t(PropertyKind::PropFormalDecl))
      ++formalCounts[anchor.getParentAttr()];
  for (auto anchor : vpiAnchors) {
    if (anchor.getVpiKind() != uint32_t(PropertyKind::PropertyInst))
      continue;
    auto outgoing = expressionOutgoing.find(declarationIds.lookup(anchor));
    if (outgoing == expressionOutgoing.end())
      continue;
    FlatSymbolRefAttr declaration;
    size_t argumentCount = 0;
    for (auto *edge : outgoing->second) {
      if (edge->selector == uint32_t(PropertyKind::PropertyDecl))
        declaration = edge->relation.getTarget().getSymbol();
      if (edge->selector == uint32_t(reflection::VPIRelationKind::ArgumentRel))
        ++argumentCount;
    }
    if (argumentCount &&
        (!declaration || argumentCount != formalCounts.lookup(declaration)))
      return anchor.emitOpError(
          "property argument count must match the exact declaration");
  }
  auto expressionRoot = [&](SimVPIObjectAnchorOp anchor) -> Operation * {
    SmallPtrSet<Operation *, 8> ancestry;
    Operation *cursor = anchor;
    while (cursor) {
      if (!ancestry.insert(cursor).second)
        return nullptr;
      if (isa<SimVPIClassParameterAssignDeclOp>(cursor))
        return cursor;
      auto declaration = dyn_cast<SimVPIObjectAnchorOp>(cursor);
      if (!declaration)
        return nullptr;
      if (declaration.getVpiKind() ==
          static_cast<uint32_t>(reflection::VPIObjectKind::Parameter))
        return declaration;
      cursor = declaration.getParentAttr()
                   ? symbolTable.lookupNearestSymbolFrom(
                         declaration, declaration.getParentAttr())
                   : nullptr;
    }
    return nullptr;
  };
  // No design database will read a pruned inventory's expression trees.
  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    using Kind = reflection::VPIObjectKind;
    Kind kind = static_cast<Kind>(anchor.getVpiKind());
    bool expression = kind == Kind::Constant || kind == Kind::Operation;
    if ((!expression && kind != Kind::Parameter) ||
        has<metadata::VpiInventoryPruned>(design))
      continue;
    uint64_t identity = declarationIds.lookup(anchor);
    Operation *root = expressionRoot(anchor);
    if (!root)
      return anchor.emitOpError("source expression requires an acyclic "
                                "parameter default or class actual root");
    if (expression) {
      Operation *parent =
          symbolTable.lookupNearestSymbolFrom(anchor, anchor.getParentAttr());
      auto incoming = expressionIncoming.lookup(identity);
      if (auto assignment =
              dyn_cast_or_null<SimVPIClassParameterAssignDeclOp>(parent)) {
        if (assignment.getRhsAttr() !=
                FlatSymbolRefAttr::get(anchor.getSymNameAttr()) ||
            !incoming.empty() || anchor.getOwnerOrdinal() != 0 ||
            anchor.getEnclosingScopeId() != assignment.getScopeId())
          return anchor.emitOpError(
              "source actual requires its exact owning RHS relation");
      } else {
        auto owner = dyn_cast_or_null<SimVPIObjectAnchorOp>(parent);
        if (!owner)
          return anchor.emitOpError(
              "source expression requires an anchor or class actual owner");
        bool operand =
            owner.getVpiKind() == static_cast<uint32_t>(Kind::Operation);
        uint32_t selector = static_cast<uint32_t>(
            operand ? reflection::VPIRelationKind::OperandRel
                    : reflection::VPIRelationKind::ExprRel);
        uint32_t mode = static_cast<uint32_t>(
            operand ? VPIRelationMode::Iterate : VPIRelationMode::Handle);
        if (incoming.size() != 1)
          return anchor.emitOpError("source expression requires one owning "
                                    "default or operand relation");
        auto &edge = *incoming.front();
        if (edge.sourceIdentity != declarationIds.lookup(parent) ||
            edge.selector != selector || edge.mode != mode ||
            (!operand && edge.ordinal != anchor.getOwnerOrdinal()))
          return edge.relation.emitOpError(
              "source expression relation disagrees with exact ownership");
      }
    }
    unsigned operands = 0;
    uint64_t ownedOrdinal = 0;
    for (GeneralRelation *entry : expressionOutgoing.lookup(identity)) {
      auto relation = entry->relation;
      bool operand =
          entry->selector ==
          static_cast<uint32_t>(reflection::VPIRelationKind::OperandRel);
      bool defaultExpr =
          entry->selector ==
          static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel);
      if (expression && !operand)
        return relation.emitOpError(
            "source operation permits only Operand relations");
      if (!operand && !defaultExpr)
        continue;
      auto target =
          relation.getTarget().getKind() == VPIObjectRefKind::Symbol
              ? symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
                    relation, relation.getTarget().getSymbol())
              : SimVPIObjectAnchorOp{};
      if (!target)
        return relation.emitOpError(
            "original value expression requires an exact anchor target");
      if (target.getVpiKind() == static_cast<uint32_t>(Kind::Parameter)) {
        if (auto parameter = dyn_cast<SimVPIObjectAnchorOp>(root)) {
          if (target.getParentAttr() != parameter.getParentAttr() ||
              target.getOwnerOrdinal() >= parameter.getOwnerOrdinal() ||
              target.getDebugName().empty())
            return relation.emitOpError(
                "source reference requires an exact preceding parameter in the "
                "same declaration scope");
        } else {
          auto assignment = cast<SimVPIClassParameterAssignDeclOp>(root);
          auto type =
              symbolTable
                  .lookupNearestSymbolFrom<SimVPILexicalClassTypespecDeclOp>(
                      assignment, assignment.getOwnerAttr());
          if (!type || target.getParentAttr() != type.getOwnerAttr() ||
              target.getDebugName().empty())
            return relation.emitOpError(
                "class actual reference must name an exact derived parameter");
          if (auto properties = reflectionProperties(target))
            for (Attribute attribute : properties.getProperties()) {
              auto property = cast<VPIPropertyAttr>(attribute);
              if (property.getSelector().getValue().getZExtValue() == 70 &&
                  cast<BoolAttr>(property.getValue()).getValue())
                return relation.emitOpError("class actual reference cannot "
                                            "name a body local parameter");
            }
        }
      } else if ((target.getVpiKind() !=
                      static_cast<uint32_t>(Kind::Constant) &&
                  target.getVpiKind() !=
                      static_cast<uint32_t>(Kind::Operation)) ||
                 target.getParentAttr() !=
                     FlatSymbolRefAttr::get(anchor.getSymNameAttr())) {
        return relation.emitOpError(
            "source operand requires an owned expression occurrence or "
            "parameter declaration");
      } else if (target.getOwnerOrdinal() != ownedOrdinal++) {
        return relation.emitOpError(
            "source expression ownership ordinals must follow owned operand "
            "order");
      }
      operands += operand;
    }
    if (kind == Kind::Operation) {
      uint32_t opcode = 0;
      for (Attribute attribute : reflectionProperties(anchor).getProperties()) {
        auto property = cast<VPIPropertyAttr>(attribute);
        if (property.getSelector().getValue().getZExtValue() == 39)
          opcode = static_cast<uint32_t>(
              cast<IntegerAttr>(property.getValue()).getInt());
      }
      const auto *descriptor = reflection::findVPISourceOperator(opcode);
      if (!descriptor || operands != descriptor->arity)
        return anchor.emitOpError(
            "source operation operand count does not match its operator");
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyNetIdentitySimNets() {
  for (SimVPINetIdentityDeclOp identity : vpiNetIdentities) {
    auto found = identitySimNets.find(identity.getId());
    if (found == identitySimNets.end())
      return identity.emitOpError(
          "requires one vpiSimNet relation to its backing net");
    GeneralRelation *simNet = found->second;
    if (simNet->targetTag != static_cast<uint32_t>(VPIObjectRefKind::Net) ||
        simNet->targetId != identity.getBackingNetId())
      return simNet->relation.emitOpError(
          "vpiSimNet target does not match the net identity's backing net");
  }
  return success();
}

} // namespace talos::sim
