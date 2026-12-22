//===- DesignDatabaseSerializationReferences.cpp - Object references ------===//
//
// The image object references of anchors, types, class members, storage, nets
// and ports; the call-site, frame-local, code-unit, event and terminal driver
// bindings; and the definition member instance relations.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

LogicalResult DesignDatabaseSerializer::resolveObjectRefs() {
  // IEEE 1800-2023 16.11 and 37.54: the call-site match-item flag marks a call
  // that a match-item projection reflects, so the validator can require every
  // flagged call to be claimed. A match-item call whose sequence has no
  // reflected projection is an ordinary call site.
  DenseSet<StringRef> projectedMatchCalls;
  for (sim::SimVPIRelationDeclOp relation : generalRelationDeclarations)
    if (relation.getSelector() == uint32_t(VPIRelationKind::MatchItemRel) &&
        relation.getTarget().getKind() == sim::VPIObjectRefKind::Symbol)
      projectedMatchCalls.insert(relation.getTarget().getSymbol().getValue());
  for (sim::SimVPICallDeclOp call : callDeclarations) {
    TableKind table = TableKind::Object;
    uint32_t index = objectIndices.lookup(call);
    if (auto statementID = call.getStatementId()) {
      table = TableKind::Statement;
      index = statementIndices.lookup(*statementID);
    }
    uint32_t packed = 0;
    if (!tryPackTableIndex(table, index, packed)) {
      call.emitOpError("call occurrence object reference cannot be packed");
      return failure();
    }
    callRefsBySymbol[call.getSymName()] = call;
    callSiteBindings.push_back(
        {call.getId(), packed,
         codeUnitObjectIndices.lookup(call.getCodeUnitId()),
         static_cast<uint32_t>(call.getIsIndirect()) |
             (classDispatchCalls.contains(call.getSymName()) ? 2u : 0u) |
             (interfaceDispatchCalls.contains(call.getSymName()) ? 4u : 0u) |
             (call.getIsMatchItem() &&
                      projectedMatchCalls.contains(call.getSymName())
                  ? callSiteSequenceMatchItem
                  : 0u) |
             (call.getUserTaskSlotAttr() ? callSiteUserSystemTask : 0u),
         call.getUserTaskSlot().value_or(0)});
  }

  for (sim::SimVPILocalDeclOp local : localDeclarations) {
    uint32_t owner = codeUnitObjectIndices.lookup(local.getCodeUnitId());
    uint32_t scope = 0;
    TableKind table = TableKind::Object;
    uint32_t index = owner;
    if (auto statement = local.getStatementScopeId()) {
      table = TableKind::Statement;
      index = statementIndices.lookup(*statement);
    }
    if (!tryPackTableIndex(table, index, scope)) {
      local.emitOpError("local procedural scope reference cannot be packed");
      return failure();
    }
    frameLocalBindings.push_back({local.getId(), objectIndices.lookup(local),
                                  owner, scope,
                                  static_cast<uint32_t>(local.getOrdinal())});
  }

  if (includeStatements) {
    for (auto [index, object] : llvm::enumerate(objects))
      if (auto storage =
              dyn_cast_if_present<sim::SimStorageDeclOp>(object.identity);
          storage && (classStaticStorage.contains(storage.getId()) ||
                      eventArrayStorage.contains(storage) ||
                      staticLocalBindings.contains(storage.getId())))
        lexicallyAnchoredObjectIndices.insert(static_cast<uint32_t>(index));
    auto codeUnitParent = [&](sim::SimVPIObjectAnchorOp anchor) {
      auto parent =
          anchor.getParentAttr()
              ? anchorsBySymbol.lookup(anchor.getParentAttr().getValue())
              : sim::SimVPIObjectAnchorOp{};
      return parent && parent.getBackingAttr() &&
             parent.getBackingAttr().getKind() ==
                 sim::VPIObjectBackingKind::CodeUnit;
    };
    for (sim::SimVPIObjectAnchorOp anchor : anchors) {
      sim::VPIObjectBackingAttr backing = anchor.getBackingAttr();
      if (!backing || backing.getKind() == sim::VPIObjectBackingKind::Class) {
        auto compact = staticObjectIndices.find(anchor);
        if (compact != staticObjectIndices.end())
          anchorRefs[anchor] = {TableKind::StaticObject, compact->second,
                                anchor.getVpiKind()};
        else
          anchorRefs[anchor] = {TableKind::Object, objectIndices.lookup(anchor),
                                anchor.getVpiKind()};
        continue;
      }
      if (backing.getKind() == sim::VPIObjectBackingKind::Scope) {
        uint64_t id = backing.getId().getValue().getZExtValue();
        uint32_t index = scopeIndices.lookup(id);
        anchorRefs[anchor] = {TableKind::Scope, index,
                              sim::vpiKindForScope(scopes[index])};
        auto parent =
            anchor.getParentAttr()
                ? anchorsBySymbol.lookup(anchor.getParentAttr().getValue())
                : sim::SimVPIObjectAnchorOp{};
        if (parent && parent.getParentAttr() &&
            vpiObjectSetContains(VPIObjectSetID::InstanceArrayObjects,
                                 parent.getVpiKind()))
          parent = anchorsBySymbol.lookup(parent.getParentAttr().getValue());
        // IEEE 1800-2023 37.85 assigns generated instances and arrays to
        // their lexical scope. Their execution parent remains the instance.
        if (parent && parent.getVpiKind() == uint32_t(VPIObjectKind::GenScope))
          generatedInstanceScopes.insert(index);
        continue;
      }
      if (backing.getKind() == sim::VPIObjectBackingKind::Storage) {
        uint64_t id = backing.getId().getValue().getZExtValue();
        auto found = physicalStorageObjectIndices.find(id);
        if (found == physicalStorageObjectIndices.end()) {
          anchor.emitOpError("backing storage was not serialized");
          return failure();
        }
        uint32_t index = found->second;
        anchorRefs[anchor] = {TableKind::Object, index, objects[index].vpiKind};
        auto parent =
            anchor.getParentAttr()
                ? anchorsBySymbol.lookup(anchor.getParentAttr().getValue())
                : sim::SimVPIObjectAnchorOp{};
        const bool inLexicalScope =
            parent &&
            (parent.getVpiKind() == uint32_t(VPIObjectKind::GenScope) ||
             parent.getVpiKind() == uint32_t(VPIObjectKind::Package));
        // The storage itself is public. Its source anchor determines lexical
        // containment for declarations outside their physical instance: a
        // package or generate variable, or a named event there or static in a
        // task, function or block, whose storage is in the enclosing module.
        if (vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                                 anchor.getVpiKind()) ||
            (anchor.getVpiKind() ==
                 static_cast<uint32_t>(VPIObjectKind::NamedEvent) &&
             (codeUnitParent(anchor) || inLexicalScope ||
              sim::has<sim::metadata::VpiStatementScope>(anchor)))) {
          objects[index].caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
          anchoredVariableStorageIDs.insert(id);
        }
        lexicallyAnchoredObjectIndices.insert(index);
        continue;
      }
      if (backing.getKind() == sim::VPIObjectBackingKind::Net) {
        uint64_t id = backing.getId().getValue().getZExtValue();
        auto found = physicalNetObjectIndices.find(id);
        if (found == physicalNetObjectIndices.end()) {
          anchor.emitOpError("backing net was not serialized");
          return failure();
        }
        uint32_t index = found->second;
        objects[index].vpiKind = anchor.getVpiKind();
        objects[index].caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
        anchorRefs[anchor] = {TableKind::Object, index, anchor.getVpiKind()};
        lexicallyAnchoredObjectIndices.insert(index);
        continue;
      }
      uint64_t id = backing.getId().getValue().getZExtValue();
      uint32_t index = codeUnitObjectIndices.lookup(id);
      anchorRefs[anchor] = {TableKind::Object, index, objects[index].vpiKind};
      objects[index].caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
      if (anchor.getParentAttr() &&
          typespecsBySymbol.contains(anchor.getParentAttr().getValue()))
        objects[index].indexName = false;
      lexicallyAnchoredObjectIndices.insert(index);
    }
    SymbolTableCollection sourceScopeSymbols;
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPICodeUnitScopeBindingOp>()) {
      auto source =
          sourceScopeSymbols.lookupNearestSymbolFrom<sim::SimVPIObjectAnchorOp>(
              binding, binding.getSourceAttr());
      auto found = anchorRefs.find(source);
      if (found == anchorRefs.end() ||
          !codeUnitObjectIndices.contains(binding.getCodeUnitId())) {
        binding.emitOpError("code-unit source scope was not serialized");
        return failure();
      }
      uint32_t packed = 0;
      if (!tryPackTableIndex(found->second.table, found->second.index,
                             packed)) {
        binding.emitOpError("code-unit source scope cannot be packed");
        return failure();
      }
      auto unit = cast<sim::SimCodeUnitDeclOp>(
          objects[codeUnitObjectIndices.lookup(binding.getCodeUnitId())]
              .identity);
      const bool taskViaFunction =
          unit.getCodeUnitKind() == sim::EntryKind::Function &&
          sim::vpiCallableSourceKind(unit) == sim::EntryKind::Task;
      codeUnitScopeBindings.push_back(
          {binding.getCodeUnitId(), packed, taskViaFunction ? 1u : 0u});
      codeUnitSourceRefs.try_emplace(binding.getCodeUnitId(), found->second);
    }
    llvm::sort(codeUnitScopeBindings, [](auto left, auto right) {
      return left.codeUnitID < right.codeUnitID;
    });
    for (auto &local : frameLocalBindings) {
      if (unpackTableIndexKind(local.scope) == TableKind::Statement)
        continue;
      auto source = codeUnitSourceRefs.find(objects[local.owner].id);
      if (source != codeUnitSourceRefs.end() &&
          !tryPackTableIndex(source->second.table, source->second.index,
                             local.scope))
        return failure();
    }
    for (auto [storage, anchor] : eventArrayStorage) {
      ImageObjectRef target = anchorRefs.lookup(anchor);
      uint32_t packed = 0;
      if (!tryPackTableIndex(target.table, target.index, packed)) {
        storage->emitError("named-event-array binding index cannot be packed");
        return failure();
      }
      eventArrayStorageBindings.push_back(
          {packed, objectIndices.lookup(storage)});
    }
    // The declaration and its scalar members share the exact semantic type
    // retained on the executable storage, including source typedef identity.
    for (sim::SimVPIObjectAnchorOp anchor : anchors) {
      if (!anchor.getParentAttr() ||
          anchor.getVpiKind() !=
              static_cast<uint32_t>(VPIObjectKind::NamedEvent))
        continue;
      auto parent = anchorsBySymbol.find(anchor.getParentAttr().getValue());
      if (parent == anchorsBySymbol.end())
        continue;
      sim::VPITypeSemanticsAttr semantic =
          eventArraySemantics.lookup(parent->second);
      while (semantic && semantic.getKind() == sim::VPITypeKind::UnpackedArray)
        semantic = cast<sim::VPITypeSemanticsAttr>(semantic.getChildren()[0]);
      if (semantic)
        eventArraySemantics[anchor] = semantic;
    }
    DenseMap<uint64_t, uint32_t> terminalDriverObjects;
    for (auto [index, object] : llvm::enumerate(objects))
      if (auto driver = dyn_cast<sim::SimDriverDeclOp>(object.identity))
        terminalDriverObjects[driver.getId()] = index;
    for (auto binding : design.getOps<sim::SimVPITerminalDriverBindingOp>()) {
      auto terminal = anchorsBySymbol.find(binding.getTerminal());
      auto low = terminalDriverObjects.find(binding.getLowDriverId());
      auto high = binding.getHighDriverId()
                      ? terminalDriverObjects.find(*binding.getHighDriverId())
                      : terminalDriverObjects.end();
      if (terminal == anchorsBySymbol.end() ||
          low == terminalDriverObjects.end() ||
          (binding.getHighDriverId() && high == terminalDriverObjects.end())) {
        binding.emitOpError("terminal or driver was not serialized");
        return failure();
      }
      auto target = anchorRefs.lookup(terminal->second);
      uint32_t packed = 0;
      if (!tryPackTableIndex(target.table, target.index, packed)) {
        binding.emitOpError("primitive terminal index cannot be packed");
        return failure();
      }
      terminalDriverBindings.push_back(
          {packed, low->second,
           high == terminalDriverObjects.end() ? UINT32_MAX : high->second,
           static_cast<uint32_t>(binding.getBitOffset())});
    }
    llvm::sort(terminalDriverBindings, [](const auto &left, const auto &right) {
      return left.terminal < right.terminal;
    });
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIEventBindingOp>()) {
      auto found = anchorsBySymbol.find(binding.getEventAttr().getValue());
      if (found == anchorsBySymbol.end()) {
        binding.emitOpError("named-event anchor was not serialized");
        return failure();
      }
      ImageObjectRef target = anchorRefs.lookup(found->second);
      uint32_t packed = 0;
      if (!tryPackTableIndex(target.table, target.index, packed)) {
        binding.emitOpError("named-event binding index cannot be packed");
        return failure();
      }
      eventBindings.push_back({packed, binding.getEventId()});
    }
    for (Operation *declaration : sourceInheritance) {
      uint32_t index = objectIndices.lookup(declaration);
      sourceInheritanceRefs[declaration] = {TableKind::Object, index,
                                            objects[index].vpiKind};
    }
    for (auto alias : unresolvedAliases) {
      uint32_t index = objectIndices.lookup(alias);
      unresolvedAliasRefs[alias] = {TableKind::Object, index,
                                    objects[index].vpiKind};
    }
    for (sim::SimVPITypespecDeclOp typespec : typespecs) {
      uint32_t index = objectIndices.lookup(typespec);
      typespecRefs[typespec] = {TableKind::Object, index,
                                objects[index].vpiKind};
    }
    for (sim::SimVPINettypeDeclOp nettype : nettypes) {
      uint32_t index = objectIndices.lookup(nettype);
      nettypeRefs[nettype] = {TableKind::Object, index, objects[index].vpiKind};
    }
    for (sim::SimVPIClassMemberDeclOp member : classMembers) {
      uint32_t index = objectIndices.lookup(member);
      classMemberRefs[member] = {TableKind::Object, index,
                                 objects[index].vpiKind};
    }
  }

  // A waveform database binds just the named events it lists.
  if (!includeStatements)
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIEventBindingOp>()) {
      sim::SimVPIObjectAnchorOp anchor =
          waveformEvents.lookup(binding.getEventAttr().getValue());
      auto index = anchor ? objectIndices.find(anchor.getOperation())
                          : objectIndices.end();
      if (index == objectIndices.end())
        continue;
      uint32_t packed = 0;
      if (!tryPackTableIndex(TableKind::Object, index->second, packed)) {
        binding.emitOpError("named-event binding index cannot be packed");
        return failure();
      }
      eventBindings.push_back({packed, binding.getEventId()});
    }
  return success();
}

LogicalResult DesignDatabaseSerializer::bindDefinitionMembers() {
  if (includeStatements) {
    for (auto [index, object] : llvm::enumerate(objects)) {
      ImageObjectRef reference{TableKind::Object, static_cast<uint32_t>(index),
                               object.vpiKind};
      if (object.kind == TALOS_RT_DESIGN_RECORD_STORAGE)
        storageRefs.try_emplace(object.id, reference);
      else if (object.kind == TALOS_RT_DESIGN_RECORD_NET) {
        if (auto identity = dyn_cast_if_present<sim::SimVPINetIdentityDeclOp>(
                object.identity))
          netIdentityRefs.try_emplace(identity.getId(), reference);
        else
          netRefs.try_emplace(object.id, reference);
      } else if (object.kind == TALOS_RT_DESIGN_RECORD_PORT)
        portRefs.try_emplace(object.id, reference);
    }

    DenseMap<uint64_t, uint32_t> definitionBindingByScope;
    for (auto [bindingIndex, binding] : llvm::enumerate(definitionBindings)) {
      if (unpackTableIndexKind(binding.sourceIndexAndTable) != TableKind::Scope)
        continue;
      uint32_t scopeIndex = unpackTableIndex(binding.sourceIndexAndTable);
      if (scopeIndex < scopes.size())
        definitionBindingByScope[scopes[scopeIndex].getId()] =
            static_cast<uint32_t>(bindingIndex);
    }
    DenseMap<std::pair<uint32_t, uint32_t>, sim::VPITypeSemanticsAttr>
        effectiveMemberTypes;
    for (sim::SimVPIDefinitionMemberSpecializationOp specialized :
         definitionMemberSpecializations) {
      auto specialization = definitionSpecializationsBySymbol.find(
          specialized.getSpecializationAttr().getValue());
      auto member = definitionMembersBySymbol.find(
          specialized.getMemberAttr().getValue());
      if (specialization == definitionSpecializationsBySymbol.end() ||
          member == definitionMembersBySymbol.end() ||
          !definitionSpecializationIndices.count(specialization->second) ||
          !definitionMemberIndices.count(member->second))
        continue;
      effectiveMemberTypes.try_emplace(
          std::make_pair(
              definitionSpecializationIndices.lookup(specialization->second),
              definitionMemberIndices.lookup(member->second)),
          specialized.getEffectiveType());
    }
    const VPITraversalDescriptor *exprEdge =
        findVPITraversal(static_cast<uint32_t>(VPIObjectKind::IODecl),
                         static_cast<uint32_t>(VPIRelationKind::ExprRel),
                         VPITraversalMode::Handle);
    const VPITraversalDescriptor *refActualEdge =
        findVPITraversal(static_cast<uint32_t>(VPIObjectKind::RefObj),
                         static_cast<uint32_t>(VPIRelationKind::ActualRel),
                         VPITraversalMode::Handle);
    for (sim::SimVPIDefinitionMemberInstanceBindingOp endpoint :
         definitionMemberInstanceBindings) {
      auto bindingIndex = definitionBindingByScope.find(endpoint.getScopeId());
      auto member =
          definitionMembersBySymbol.find(endpoint.getMemberAttr().getValue());
      if (bindingIndex == definitionBindingByScope.end() ||
          member == definitionMembersBySymbol.end() ||
          !definitionMemberIndices.count(member->second)) {
        endpoint.emitOpError(
            "VPI definition-member endpoint cannot be encoded");
        return failure();
      }
      DefinitionBindingRecord &binding =
          definitionBindings[bindingIndex->second];
      uint32_t memberIndex = definitionMemberIndices.lookup(member->second);
      const DefinitionRecord &definition = definitions[binding.definition];
      if (memberIndex < definition.firstMember ||
          memberIndex - definition.firstMember >= definition.memberCount) {
        endpoint.emitOpError("VPI endpoint member belongs to another scope "
                             "definition");
        return failure();
      }
      if (member->second.getVpiKind() == uint32_t(VPIObjectKind::ParamAssign)) {
        auto reference = endpoint.getExprTarget();
        auto child = definitionBindingByScope.find(
            reference.getId().getValue().getZExtValue());
        auto target =
            definitionMembersBySymbol.find(reference.getSymbol().getValue());
        if (reference.getKind() != sim::VPIObjectRefKind::DefinitionMember ||
            child == definitionBindingByScope.end() ||
            target == definitionMembersBySymbol.end() ||
            !definitionMemberIndices.count(target->second)) {
          endpoint.emitOpError("assignment Lhs endpoint was not serialized");
          return failure();
        }
        auto pair = std::make_pair(
            child->second, definitionMemberIndices.lookup(target->second));
        auto [entry, inserted] =
            boundMemberIndices.try_emplace(pair, expressionBoundMembers.size());
        if (inserted)
          expressionBoundMembers.push_back(pair);
        uint32_t slot = binding.firstMemberEndpoint +
                        definitionMemberEndpointOrdinals.lookup(memberIndex);
        if (entry->second >= (uint32_t{1} << 30) ||
            slot >= definitionMemberEndpoints.size() ||
            definitionMemberEndpoints[slot].targetIndexAndTable != UINT32_MAX) {
          endpoint.emitOpError(
              "assignment endpoint is duplicate or not encodable");
          return failure();
        }
        definitionMemberEndpoints[slot].targetIndexAndTable = entry->second;
        continue;
      }
      uint64_t id = endpoint.getExprTarget().getId().getValue().getZExtValue();
      std::optional<ImageObjectRef> target;
      switch (endpoint.getExprTarget().getKind()) {
      case sim::VPIObjectRefKind::Storage: {
        auto found = storageRefs.find(id);
        if (found != storageRefs.end())
          target = found->second;
        break;
      }
      case sim::VPIObjectRefKind::Net: {
        auto found = netRefs.find(id);
        if (found != netRefs.end())
          target = found->second;
        break;
      }
      case sim::VPIObjectRefKind::NetIdentity: {
        auto found = netIdentityRefs.find(id);
        if (found != netIdentityRefs.end())
          target = found->second;
        break;
      }
      case sim::VPIObjectRefKind::Statement:
      case sim::VPIObjectRefKind::CodeUnit:
      case sim::VPIObjectRefKind::EnumConstant:
      case sim::VPIObjectRefKind::Port:
      case sim::VPIObjectRefKind::Symbol:
      case sim::VPIObjectRefKind::DefinitionMember:
        break;
      }
      bool ref =
          member->second.getDirection().value_or(
              sim::VPIIODirection::Undefined) == sim::VPIIODirection::Ref;
      if (ref) {
        auto effective = effectiveMemberTypes.find(
            std::make_pair(binding.specialization, memberIndex));
        auto storage = target && target->index < objects.size()
                           ? dyn_cast_if_present<sim::SimStorageDeclOp>(
                                 objects[target->index].identity)
                           : sim::SimStorageDeclOp{};
        if (effective == effectiveMemberTypes.end() || !storage ||
            !sim::areEquivalentVPIRefTypes(effective->second,
                                           storage.getVpiTypeAttr())) {
          endpoint.emitOpError(
              "ref actual type does not match its specialized member "
              "type: formal ")
              << (effective == effectiveMemberTypes.end()
                      ? Attribute{}
                      : Attribute(effective->second))
              << ", actual "
              << (storage ? Attribute(storage.getVpiTypeAttr()) : Attribute{});
          return failure();
        }
      }
      bool legalTarget =
          target && exprEdge &&
          (ref ? endpoint.getExprTarget().getKind() ==
                         sim::VPIObjectRefKind::Storage &&
                     refActualEdge &&
                     vpiObjectSetContains(
                         exprEdge->targets,
                         static_cast<uint32_t>(VPIObjectKind::RefObj)) &&
                     vpiObjectSetContains(refActualEdge->targets,
                                          target->vpiKind)
               : vpiObjectSetContains(exprEdge->targets, target->vpiKind));
      if (!legalTarget) {
        endpoint.emitOpError(
            "expression endpoint is not legal for a VPI IO declaration");
        return failure();
      }
      uint32_t packedTarget = 0;
      if (!tryPackTableIndex(target->table, target->index, packedTarget)) {
        endpoint.emitOpError("VPI expression endpoint cannot be packed");
        return failure();
      }
      uint32_t slot = binding.firstMemberEndpoint +
                      definitionMemberEndpointOrdinals.lookup(memberIndex);
      if (slot >= definitionMemberEndpoints.size() ||
          definitionMemberEndpoints[slot].targetIndexAndTable != UINT32_MAX) {
        endpoint.emitOpError(
            "duplicate VPI definition-member expression endpoint");
        return failure();
      }
      definitionMemberEndpoints[slot].targetIndexAndTable = packedTarget;
    }

    struct PreparedMemberInstanceRelation {
      sim::SimVPIDefinitionMemberInstanceRelationOp declaration;
      uint32_t binding = 0;
      uint32_t memberAndFlags = 0;
      uint16_t selector = 0;
      uint16_t mode = 0;
      uint32_t inverseSelector = 0;
      uint32_t ordinal = 0;
      uint32_t packedTarget = 0;
    };
    SmallVector<PreparedMemberInstanceRelation> preparedRelations;
    preparedRelations.reserve(
        definitionMemberInstanceRelationDeclarations.size());
    for (sim::SimVPIDefinitionMemberInstanceRelationOp relation :
         definitionMemberInstanceRelationDeclarations) {
      auto binding = definitionBindingByScope.find(relation.getScopeId());
      auto member =
          definitionMembersBySymbol.find(relation.getMemberAttr().getValue());
      uint64_t targetId =
          relation.getTarget().getId().getValue().getZExtValue();
      auto target = portRefs.find(targetId);
      if (binding == definitionBindingByScope.end() ||
          member == definitionMembersBySymbol.end() ||
          !definitionMemberIndices.count(member->second) ||
          relation.getTarget().getKind() != sim::VPIObjectRefKind::Port ||
          target == portRefs.end()) {
        relation.emitOpError(
            "VPI definition-member instance relation cannot be encoded");
        return failure();
      }
      uint32_t memberIndex = definitionMemberIndices.lookup(member->second);
      if (memberIndex >= kDefinitionMemberRefObjectFlag ||
          target->second.vpiKind !=
              static_cast<uint32_t>(VPIObjectKind::Port)) {
        relation.emitOpError(
            "VPI definition-member instance relation endpoint is invalid");
        return failure();
      }
      const DefinitionBindingRecord &sourceBinding =
          definitionBindings[binding->second];
      const DefinitionRecord &sourceDefinition =
          definitions[sourceBinding.definition];
      if (memberIndex < sourceDefinition.firstMember ||
          memberIndex - sourceDefinition.firstMember >=
              sourceDefinition.memberCount ||
          member->second.getDirection().value_or(
              sim::VPIIODirection::Undefined) != sim::VPIIODirection::Ref) {
        relation.emitOpError(
            "VPI definition-member relation source is not a RefObj");
        return failure();
      }
      uint32_t endpointIndex =
          sourceBinding.firstMemberEndpoint +
          definitionMemberEndpointOrdinals.lookup(memberIndex);
      if (endpointIndex >= definitionMemberEndpoints.size() ||
          definitionMemberEndpoints[endpointIndex].targetIndexAndTable ==
              UINT32_MAX) {
        relation.emitOpError(
            "VPI definition-member relation source has no instance endpoint");
        return failure();
      }
      auto mode = static_cast<VPITraversalMode>(
          static_cast<uint32_t>(relation.getMode()));
      const VPITraversalDescriptor *edge =
          findVPITraversal(static_cast<uint32_t>(VPIObjectKind::RefObj),
                           relation.getSelector(), mode);
      if (!edge ||
          edge->automaticRelation !=
              VPIAutomaticRelation::DefinitionMemberInstanceRelation ||
          edge->inverseSelector == 0 ||
          !vpiObjectSetContains(edge->targets, target->second.vpiKind)) {
        relation.emitOpError(
            "relation is not legal in the generated VPI object model");
        return failure();
      }
      uint32_t packedTarget = 0;
      if (!tryPackTableIndex(target->second.table, target->second.index,
                             packedTarget)) {
        relation.emitOpError("VPI port target cannot be packed");
        return failure();
      }
      auto port = dyn_cast_if_present<sim::SimPortDeclOp>(
          objects[target->second.index].identity);
      if (edge->inverseSelector ==
              static_cast<uint32_t>(VPIRelationKind::LowConnRel) &&
          (!port || port.getDirection() != sim::PortDirection::InOut)) {
        relation.emitOpError(
            "owning ref port must have inout execution direction");
        return failure();
      }
      preparedRelations.push_back(
          {relation, binding->second,
           kDefinitionMemberRefObjectFlag | memberIndex,
           static_cast<uint16_t>(relation.getSelector()),
           static_cast<uint16_t>(relation.getMode()), edge->inverseSelector,
           static_cast<uint32_t>(relation.getOrdinal()), packedTarget});
    }
    llvm::sort(preparedRelations, [](const auto &left, const auto &right) {
      return std::make_tuple(left.binding, left.memberAndFlags, left.selector,
                             left.mode, left.ordinal, left.packedTarget) <
             std::make_tuple(right.binding, right.memberAndFlags,
                             right.selector, right.mode, right.ordinal,
                             right.packedTarget);
    });
    std::tuple<uint32_t, uint32_t, uint16_t, uint16_t> previousKey{};
    bool haveKey = false;
    uint32_t expectedOrdinal = 0;
    llvm::DenseSet<uint32_t> targetsInGroup;
    llvm::DenseSet<std::pair<uint32_t, uint32_t>> inverseKeys;
    llvm::DenseSet<uint32_t> refLowConnectionPorts;
    for (PreparedMemberInstanceRelation &relation : preparedRelations) {
      auto key = std::make_tuple(relation.binding, relation.memberAndFlags,
                                 relation.selector, relation.mode);
      if (!haveKey || key != previousKey) {
        if (definitionMemberInstanceRelations.size() == UINT32_MAX ||
            definitionMemberInstanceRelationTargets.size() >=
                kDefinitionMemberInstanceTargetFlag) {
          relation.declaration.emitOpError(
              "VPI definition-member relation table exceeds 32-bit indices");
          return failure();
        }
        definitionMemberInstanceRelations.push_back(
            {relation.binding, relation.memberAndFlags, relation.selector,
             relation.mode,
             static_cast<uint32_t>(
                 definitionMemberInstanceRelationTargets.size()),
             0});
        previousKey = key;
        haveKey = true;
        expectedOrdinal = 0;
        targetsInGroup.clear();
      }
      if (relation.ordinal != expectedOrdinal++) {
        relation.declaration.emitOpError(
            "VPI definition-member relation ordinals must be dense");
        return failure();
      }
      if (!targetsInGroup.insert(relation.packedTarget).second) {
        relation.declaration.emitOpError(
            "duplicate target in a VPI definition-member relation");
        return failure();
      }
      uint32_t inverseSelector = relation.inverseSelector;
      if (!inverseKeys.insert({relation.packedTarget, inverseSelector})
               .second) {
        relation.declaration.emitOpError(
            "VPI port has more than one reference connection");
        return failure();
      }
      if (definitionMemberInstanceRelationTargets.size() >=
              kDefinitionMemberInstanceTargetFlag ||
          definitionMemberInstanceRelations.back().targetCount == UINT32_MAX) {
        relation.declaration.emitOpError(
            "VPI definition-member relation target table exceeds its "
            "compact encoding");
        return failure();
      }
      uint32_t targetIndex =
          static_cast<uint32_t>(definitionMemberInstanceRelationTargets.size());
      definitionMemberInstanceRelationTargets.push_back(relation.packedTarget);
      definitionMemberInstanceRelationInverses.push_back({targetIndex});
      if (inverseSelector == static_cast<uint32_t>(VPIRelationKind::LowConnRel))
        refLowConnectionPorts.insert(relation.packedTarget);
      ++definitionMemberInstanceRelations.back().targetCount;
    }
    llvm::sort(
        definitionMemberInstanceRelationInverses,
        [&](const auto &left, const auto &right) {
          return std::tie(definitionMemberInstanceRelationTargets[left.target],
                          left.target) <
                 std::tie(definitionMemberInstanceRelationTargets[right.target],
                          right.target);
        });

    // Ref ports have a synthetic RefObj as their low connection. Ordinary
    // whole ports keep the canonical net/variable connection below.
    for (uint32_t packedPort : refLowConnectionPorts) {
      Record &port = objects[unpackTableIndex(packedPort)];
      port.caps &= ~TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE;
      port.caps |= TALOS_RT_DESIGN_CAP_PORT_REF;
      wholePortConnections.erase(port.id);
    }
  }
  return success();
}

} // namespace talos::bytecode
