//===- SimulationDesignVerifierDefinitions.cpp - VPI definitions ----------===//
//
// DesignVerifier's phases for the VPI definitions: their members, and the
// members' instance bindings and relations.
//
//===----------------------------------------------------------------------===//

#include "SimulationDesignVerifier.h"

#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/VPITimingCheck.h"

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::sim {

LogicalResult DesignVerifier::verifyDefinitionMembers() {
  SmallVector<Attribute> definitionMemberOrder;
  llvm::DenseMap<Attribute, llvm::DenseSet<StringAttr>> definitionMemberNames;
  for (SimVPIDefinitionMemberDeclOp member : definitionMembers) {
    if (!member.getMemberName().empty() &&
        !definitionMemberNames[member.getDefinitionAttr()]
             .insert(member.getMemberNameAttr())
             .second)
      return member.emitOpError(
          "duplicates a declaration name in the same VPI definition");
    auto [definitionEntry, newDefinition] =
        definitionMemberOrdinals.try_emplace(member.getDefinitionAttr());
    if (newDefinition)
      definitionMemberOrder.push_back(member.getDefinitionAttr());
    auto &ordinals = definitionEntry->second;
    auto [sameOrdinal, inserted] =
        ordinals.try_emplace(member.getOrdinal(), member);
    if (!inserted)
      return member.emitOpError()
             << "duplicates member ordinal " << member.getOrdinal()
             << " in the same VPI definition (first declared by "
             << sameOrdinal->second.getSymName() << ")";
  }
  for (Attribute definition : definitionMemberOrder) {
    const auto &ordinals = definitionMemberOrdinals.find(definition)->second;
    for (uint64_t ordinal = 0; ordinal != ordinals.size(); ++ordinal)
      if (!ordinals.contains(ordinal))
        return design.emitOpError()
               << "VPI definition " << definition
               << " member ordinals must be dense declaration order";
  }

  for (auto anchor : vpiAnchors) {
    using Kind = reflection::VPIObjectKind;
    if (anchor.getVpiKind() != static_cast<uint32_t>(Kind::Parameter) &&
        anchor.getVpiKind() != static_cast<uint32_t>(Kind::TypeParameter))
      continue;
    auto scope = scopes.find(anchor.getEnclosingScopeId());
    if (scope == scopes.end() || !scope->second.getVpiDefinitionAttr())
      continue;
    if (auto parent = anchor.getParentAttr()) {
      auto owner = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
          anchor, parent);
      auto backing = owner ? owner.getBackingAttr() : VPIObjectBackingAttr{};
      if (!backing || backing.getKind() != VPIObjectBackingKind::Scope ||
          backing.getId().getValue().getZExtValue() !=
              anchor.getEnclosingScopeId())
        continue;
    }
    auto members =
        definitionMemberOrdinals.find(scope->second.getVpiDefinitionAttr());
    if (members == definitionMemberOrdinals.end())
      continue;
    if (llvm::any_of(members->second, [](const auto &entry) {
          auto member = entry.second;
          uint32_t kind = member.getVpiKind();
          return kind == static_cast<uint32_t>(Kind::Parameter) ||
                 kind == static_cast<uint32_t>(Kind::TypeParameter);
        }))
      return anchor.emitOpError("parameter inventory cannot mix shared "
                                "definition members and instance anchors");
  }

  llvm::DenseMap<Attribute, llvm::DenseSet<Attribute>> specializedMembers;
  for (SimVPIDefinitionMemberSpecializationOp binding :
       definitionMemberSpecializations) {
    auto &members = specializedMembers[binding.getSpecializationAttr()];
    if (!members.insert(binding.getMemberAttr()).second)
      return binding.emitOpError(
          "duplicates a member binding in the same VPI specialization");
    specializedMemberTypes.try_emplace(
        std::make_pair(Attribute(binding.getSpecializationAttr()),
                       Attribute(binding.getMemberAttr())),
        binding.getEffectiveType());
  }
  for (SimVPIDefinitionSpecializationDeclOp specialization :
       definitionSpecializations) {
    size_t expectedMemberCount = 0;
    if (auto definition =
            definitionMemberOrdinals.find(specialization.getDefinitionAttr());
        definition != definitionMemberOrdinals.end())
      for (auto entry : definition->second)
        expectedMemberCount += entry.second.getVpiKind() !=
                               uint32_t(reflection::VPIObjectKind::ParamAssign);
    size_t actualMemberCount = 0;
    auto specializationMembers = specializedMembers.find(
        FlatSymbolRefAttr::get(specialization.getSymNameAttr()));
    if (specializationMembers != specializedMembers.end())
      actualMemberCount = specializationMembers->second.size();
    if (actualMemberCount != expectedMemberCount)
      return specialization.emitOpError()
             << "must bind every member in its VPI definition (expected "
             << expectedMemberCount << ", got " << actualMemberCount << ")";
  }
  for (Operation &op : design.getBody().front()) {
    auto scope = dyn_cast<SimScopeDeclOp>(op);
    if (!scope || !scope.getVpiDefinitionAttr() ||
        scope.getVpiSpecializationAttr())
      continue;
    auto definition =
        definitionMemberOrdinals.find(scope.getVpiDefinitionAttr());
    if (definition != definitionMemberOrdinals.end() &&
        !definition->second.empty())
      return scope.emitOpError(
          "VPI definition with members requires a specialization");
  }
  return success();
}

LogicalResult DesignVerifier::verifyMemberInstanceBindings() {
  llvm::DenseSet<std::pair<uint64_t, Attribute>> assignmentTargets;
  for (SimVPIDefinitionMemberInstanceBindingOp binding :
       definitionMemberInstanceBindings) {
    auto scope = scopes.find(binding.getScopeId());
    if (scope == scopes.end())
      return binding.emitOpError("references an unknown scope ID");
    auto member =
        symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
            binding, binding.getMemberAttr());
    if (!member)
      continue;
    if (scope->second.getVpiDefinitionAttr() != member.getDefinitionAttr())
      return binding.emitOpError(
          "member does not belong to the scope's VPI definition");
    if (member.getVpiKind() ==
        uint32_t(reflection::VPIObjectKind::ParamAssign)) {
      auto endpoint = binding.getExprTarget();
      if (endpoint.getKind() != VPIObjectRefKind::DefinitionMember)
        return binding.emitOpError(
            "assignment Lhs requires an exact contextual parameter");
      auto childScope = scopes.find(endpoint.getId().getValue().getZExtValue());
      auto target =
          symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
              binding, endpoint.getSymbol());
      uint32_t targetKind =
          member.getParamAssignType()
              ? uint32_t(reflection::VPIObjectKind::TypeParameter)
              : uint32_t(reflection::VPIObjectKind::Parameter);
      if (childScope == scopes.end() || !target || target.getIsLocalParam() ||
          target.getVpiKind() != targetKind ||
          !childScope->second.getParentAttr() ||
          *childScope->second.getParent() != binding.getScopeId() ||
          childScope->second.getVpiDefinitionAttr() !=
              target.getDefinitionAttr())
        return binding.emitOpError("assignment Lhs must name a nonlocal "
                                   "parameter of an exact child instance");
      if (!assignmentTargets
               .insert({uint64_t(binding.getScopeId()), Attribute(endpoint)})
               .second)
        return binding.emitOpError(
            "duplicates a parameter override target in one parent instance");
      if (!instanceMemberBindings
               .try_emplace(std::make_pair(binding.getScopeId(),
                                           Attribute(binding.getMemberAttr())),
                            binding)
               .second)
        return binding.emitOpError(
            "duplicates an instance binding for the same VPI member");
      continue;
    }
    if (member.getVpiKind() != uint32_t(reflection::VPIObjectKind::IODecl))
      return binding.emitOpError(
          "endpoint member requires IODecl or ParamAssign kind");
    if (binding.getExprTarget().getKind() == VPIObjectRefKind::DefinitionMember)
      return binding.emitOpError(
          "IO endpoint must be whole storage or a declared net");

    uint64_t targetId =
        binding.getExprTarget().getId().getValue().getZExtValue();
    uint64_t targetScope = 0;
    uint32_t targetKind = 0;
    VPITypeSemanticsAttr targetType;
    auto missingTarget = [&]() -> LogicalResult {
      return binding.emitOpError()
             << "references an unknown expression "
             << stringifyVPIObjectRefKind(binding.getExprTarget().getKind())
             << " ID " << targetId;
    };
    switch (binding.getExprTarget().getKind()) {
    case VPIObjectRefKind::Storage: {
      auto found = storagesById.find(targetId);
      if (found == storagesById.end())
        return missingTarget();
      targetScope = found->second.getScopeId();
      targetType = found->second.getVpiTypeAttr();
      targetKind = vpiKindForStorage(targetType);
      break;
    }
    case VPIObjectRefKind::Net: {
      auto found = nets.find(targetId);
      if (found == nets.end())
        return missingTarget();
      targetScope = found->second.getScopeId();
      targetType = found->second.getVpiTypeAttr();
      targetKind = vpiKindForNet(targetType);
      break;
    }
    case VPIObjectRefKind::NetIdentity: {
      auto found = vpiNetIdentitiesById.find(targetId);
      if (found == vpiNetIdentitiesById.end())
        return missingTarget();
      targetScope = found->second.getScopeId();
      targetType = found->second.getVpiTypeAttr();
      targetKind = vpiKindForNet(targetType);
      break;
    }
    case VPIObjectRefKind::Statement:
    case VPIObjectRefKind::CodeUnit:
    case VPIObjectRefKind::EnumConstant:
    case VPIObjectRefKind::Port:
    case VPIObjectRefKind::Symbol:
    case VPIObjectRefKind::DefinitionMember:
      return binding.emitOpError(
          "expression endpoint must be whole storage or a declared net");
    }
    VPIIODirection direction =
        member.getDirection().value_or(VPIIODirection::Undefined);
    if (direction == VPIIODirection::Ref) {
      auto specialization = scope->second.getVpiSpecializationAttr();
      auto effective = specialization
                           ? specializedMemberTypes.find(std::make_pair(
                                 Attribute(specialization),
                                 Attribute(binding.getMemberAttr())))
                           : specializedMemberTypes.end();
      if (effective == specializedMemberTypes.end() ||
          !areEquivalentVPIRefTypes(effective->second, targetType))
        return binding.emitOpError(
                   "ref actual type does not match its specialized member "
                   "type: formal ")
               << (effective == specializedMemberTypes.end()
                       ? Attribute{}
                       : Attribute(effective->second))
               << ", actual " << Attribute(targetType);
    }
    // An ordinary formal resolves inside its elaborated instance. A ref
    // formal instead resolves to the caller's actual and is normally owned by
    // another scope.
    if (direction != VPIIODirection::Ref && targetScope != binding.getScopeId())
      return binding.emitOpError(
          "non-ref expression endpoint belongs to a different scope");
    const auto *exprEdge = reflection::findVPITraversal(
        static_cast<uint32_t>(reflection::VPIObjectKind::IODecl),
        static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel),
        reflection::VPITraversalMode::Handle);
    const auto *actualEdge = reflection::findVPITraversal(
        static_cast<uint32_t>(reflection::VPIObjectKind::RefObj),
        static_cast<uint32_t>(reflection::VPIRelationKind::ActualRel),
        reflection::VPITraversalMode::Handle);
    bool legalEndpoint =
        direction == VPIIODirection::Ref
            ? binding.getExprTarget().getKind() == VPIObjectRefKind::Storage &&
                  exprEdge && actualEdge &&
                  reflection::vpiObjectSetContains(
                      exprEdge->targets,
                      static_cast<uint32_t>(
                          reflection::VPIObjectKind::RefObj)) &&
                  reflection::vpiObjectSetContains(actualEdge->targets,
                                                   targetKind)
            : exprEdge && reflection::vpiObjectSetContains(exprEdge->targets,
                                                           targetKind);
    if (!legalEndpoint)
      return binding.emitOpError(
          "expression endpoint is not legal for a VPI IO declaration");
    bool virtualInterface =
        targetKind ==
        static_cast<uint32_t>(reflection::VPIObjectKind::VirtualInterfaceVar);
    if (virtualInterface ? direction != VPIIODirection::Undefined &&
                               direction != VPIIODirection::Ref
                         : direction != VPIIODirection::Input &&
                               direction != VPIIODirection::Output &&
                               direction != VPIIODirection::InOut &&
                               direction != VPIIODirection::Ref)
      return binding.emitOpError(
          "expression endpoint is incompatible with the IO declaration "
          "direction");
    auto [sameBinding, inserted] = instanceMemberBindings.try_emplace(
        std::make_pair(binding.getScopeId(),
                       Attribute(binding.getMemberAttr())),
        binding);
    if (!inserted)
      return binding.emitOpError(
          "duplicates an instance binding for the same VPI member");
  }

  for (const auto &entry : scopes) {
    auto scope = entry.second;
    auto members = definitionMemberOrdinals.find(scope.getVpiDefinitionAttr());
    if (members == definitionMemberOrdinals.end())
      continue;
    for (const auto &item : members->second) {
      auto member = item.second;
      if (member.getVpiKind() ==
              uint32_t(reflection::VPIObjectKind::ParamAssign) &&
          !instanceMemberBindings.count(
              std::make_pair(uint64_t(scope.getId()),
                             Attribute(FlatSymbolRefAttr::get(member)))))
        return scope.emitOpError(
            "requires every parameter assignment's exact child endpoint");
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyMemberInstanceRelations() {
  auto memberRelationKey = [](uint64_t scope, Attribute member,
                              uint32_t selector, uint32_t mode) {
    return std::make_tuple(scope, member, selector, mode);
  };
  llvm::DenseMap<
      std::tuple<uint64_t, Attribute, uint32_t, uint32_t>,
      llvm::DenseMap<uint64_t, SimVPIDefinitionMemberInstanceRelationOp>>
      memberRelationOrdinals;
  llvm::DenseMap<std::tuple<uint64_t, Attribute, uint32_t, uint32_t>,
                 llvm::DenseSet<uint64_t>>
      memberRelationTargets;
  auto isStrictDescendantScope = [&](uint64_t candidate, uint64_t ancestor) {
    if (candidate == ancestor)
      return false;
    for (size_t depth = 0; depth != scopes.size(); ++depth) {
      auto scope = scopes.find(candidate);
      if (scope == scopes.end() || !scope->second.getParentAttr())
        return false;
      candidate = *scope->second.getParent();
      if (candidate == ancestor)
        return true;
    }
    return false;
  };
  for (SimVPIDefinitionMemberInstanceRelationOp relation :
       definitionMemberInstanceRelations) {
    auto scope = scopes.find(relation.getScopeId());
    if (scope == scopes.end())
      return relation.emitOpError("references an unknown scope ID");
    auto member =
        symbolTable.lookupNearestSymbolFrom<SimVPIDefinitionMemberDeclOp>(
            relation, relation.getMemberAttr());
    if (!member)
      continue;
    if (scope->second.getVpiDefinitionAttr() != member.getDefinitionAttr())
      return relation.emitOpError(
          "member does not belong to the scope's VPI definition");
    if (member.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::IODecl) ||
        member.getDirection().value_or(VPIIODirection::Undefined) !=
            VPIIODirection::Ref)
      return relation.emitOpError(
          "source member does not materialize a RefObj");
    if (!instanceMemberBindings.contains(std::make_pair(
            relation.getScopeId(), Attribute(relation.getMemberAttr()))))
      return relation.emitOpError(
          "source member has no expression endpoint in this instance");
    if (relation.getTarget().getKind() != VPIObjectRefKind::Port)
      return relation.emitOpError("target must be a canonical VPI port");
    uint64_t targetId = relation.getTarget().getId().getValue().getZExtValue();
    auto port = portsById.find(targetId);
    if (port == portsById.end())
      return relation.emitOpError("references an unknown port target ID");
    auto mode = static_cast<reflection::VPITraversalMode>(
        static_cast<uint32_t>(relation.getMode()));
    const auto *edge = reflection::findVPITraversal(
        static_cast<uint32_t>(reflection::VPIObjectKind::RefObj),
        relation.getSelector(), mode);
    if (!edge ||
        edge->automaticRelation != reflection::VPIAutomaticRelation::
                                       DefinitionMemberInstanceRelation ||
        !reflection::vpiObjectSetContains(
            edge->targets,
            static_cast<uint32_t>(reflection::VPIObjectKind::Port)))
      return relation.emitOpError(
          "relation is not legal for a generated RefObj traversal");
    uint64_t targetScope = port->second.getScopeId();
    if (relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIObjectKind::Port) &&
        targetScope != relation.getScopeId())
      return relation.emitOpError(
          "vpiPort target must belong to the RefObj instance");
    if (relation.getSelector() ==
            static_cast<uint32_t>(reflection::VPIRelationKind::PortInstRel) &&
        !isStrictDescendantScope(targetScope, relation.getScopeId()))
      return relation.emitOpError(
          "vpiPortInst target must belong to a descendant instance");
    uint32_t inverseSelector = edge->inverseSelector;
    if (inverseSelector == 0)
      return relation.emitOpError(
          "generated RefObj traversal has no inverse selector");
    if (inverseSelector ==
            static_cast<uint32_t>(reflection::VPIRelationKind::LowConnRel) &&
        port->second.getDirection() != PortDirection::InOut)
      return relation.emitOpError(
          "owning ref port must have inout execution direction");
    if (!memberRelationInverseKeys.insert({targetId, inverseSelector}).second)
      return relation.emitOpError(
          "target port already has a reference connection");
    auto key = memberRelationKey(
        relation.getScopeId(), Attribute(relation.getMemberAttr()),
        relation.getSelector(), static_cast<uint32_t>(relation.getMode()));
    auto [sameOrdinal, insertedOrdinal] =
        memberRelationOrdinals[key].try_emplace(relation.getOrdinal(),
                                                relation);
    if (!insertedOrdinal)
      return relation.emitOpError("duplicates an ordinal in the same relation");
    if (!memberRelationTargets[key].insert(targetId).second)
      return relation.emitOpError("duplicates a target in the same relation");
  }
  for (const auto &entry : memberRelationOrdinals) {
    const auto &ordinals = entry.second;
    for (uint64_t ordinal = 0; ordinal != ordinals.size(); ++ordinal)
      if (!ordinals.contains(ordinal))
        return design.emitOpError(
            "VPI definition-member relation ordinals must be dense");
  }
  return success();
}

} // namespace talos::sim
