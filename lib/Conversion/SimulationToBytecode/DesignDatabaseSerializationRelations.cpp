//===- DesignDatabaseSerializationRelations.cpp - Reflection relations ----===//
//
// Emitting relations, and the relations of the image: automatic,
// procedural-variable, lexical and type, class member and dispatch, statement
// and general relations, and the relation index; and resolving the physical
// references, expressions and definition members that relations and
// expressions name.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

#include <algorithm>
#include <cstddef>
#include <string>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

std::pair<uint64_t, uint32_t> DesignDatabaseSerializer::relationIdentity(
    uint32_t sourceIndex, uint16_t selector, uint16_t packedSource,
    uint32_t packedTarget) {
  uint64_t source =
      (uint64_t{sourceIndex} << 32) | (uint64_t{selector} << 16) | packedSource;
  return std::pair(source, packedTarget);
}

LogicalResult DesignDatabaseSerializer::addAutomaticRelation(
    TableKind sourceTable, uint32_t sourceIndex, uint32_t sourceKind,
    TableKind targetTable, uint32_t targetIndex, uint32_t targetKind,
    VPIAutomaticRelation automaticKind, uint32_t selectorFilter) {
  if (sourceKind == 0 || targetKind == 0)
    return success();
  uint32_t packedTarget = 0;
  if (!tryPackTableIndex(targetTable, targetIndex, packedTarget))
    return design.emitOpError(
        "automatic VPI relation target index cannot be packed");
  auto [first, last] = automaticEdges(sourceKind);
  for (auto edge = first; edge != last; ++edge) {
    if (edge->automaticRelation != automaticKind ||
        (selectorFilter && edge->selector != selectorFilter) ||
        !vpiObjectSetContains(edge->targets, targetKind))
      continue;
    bool iterate = edge->mode == VPITraversalMode::Iterate;
    uint16_t packedSource = 0;
    if (!tryPackRelationSource(sourceTable, sourceKind, iterate, packedSource))
      return design.emitOpError(
          "automatic VPI relation source kind cannot be packed");
    if (!relationIdentities
             .insert(relationIdentity(sourceIndex, edge->selector, packedSource,
                                      packedTarget))
             .second)
      continue;
    uint32_t ordinal = 0;
    if (iterate) {
      uint64_t ordinalKey =
          (uint64_t{static_cast<uint8_t>(sourceTable)} << 48) |
          (uint64_t{sourceIndex} << 18) | (uint64_t{edge->selector} << 2) | 1;
      ordinal = automaticOrdinals[ordinalKey]++;
    }
    if (relations.size() == UINT32_MAX)
      return design.emitOpError(
          "reflection relation table exceeds 32-bit indices");
    relations.push_back({sourceTable, sourceIndex, iterate, packedTarget,
                         ordinal, static_cast<uint16_t>(edge->selector),
                         packedSource});
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::addRelation(
    Operation *sourceOperation, TableKind sourceTable, uint32_t sourceIndex,
    uint32_t sourceKind, uint32_t selector, VPITraversalMode mode,
    TableKind targetTable, uint32_t targetIndex, uint32_t targetKind,
    uint32_t ordinal) {
  const VPITraversalDescriptor *edge =
      findVPITraversal(sourceKind, selector, mode);
  if (!edge || !vpiObjectSetContains(edge->targets, targetKind))
    return sourceOperation->emitError(
        "preserved VPI relation is not legal in the generated object "
        "model");
  uint32_t packedTarget = 0;
  if (!tryPackTableIndex(targetTable, targetIndex, packedTarget))
    return sourceOperation->emitError(
        "preserved VPI relation target index cannot be packed");
  bool iterate = mode == VPITraversalMode::Iterate;
  uint16_t packedSource = 0;
  if (!tryPackRelationSource(sourceTable, sourceKind, iterate, packedSource))
    return sourceOperation->emitError(
        "preserved VPI relation source kind cannot be packed");
  const bool sharedDeclarationSlot =
      isa<sim::SimVPIRelationDeclOp>(sourceOperation) && iterate &&
      sim::vpiIteratorHasSharedDeclarationSlots(sourceKind, selector,
                                                targetKind);
  if (!relationIdentities
           .insert(relationIdentity(sourceIndex, selector, packedSource,
                                    packedTarget))
           .second &&
      !sharedDeclarationSlot)
    return success();
  if (relations.size() == UINT32_MAX)
    return sourceOperation->emitError(
        "reflection relation table exceeds 32-bit indices");
  relations.push_back({sourceTable, sourceIndex, iterate, packedTarget, ordinal,
                       static_cast<uint16_t>(selector), packedSource});
  return success();
}

LogicalResult DesignDatabaseSerializer::addAutomaticRelations() {
  if (includeStatements) {
    // A whole-source port's vpiLowConn is the canonical vpiReg/vpiNet object.
    // Same-name ports have a distinct, deliberately unindexed vpiPort
    // identity; explicitly renamed ports retain their indexed formal name.
    for (auto [sourceIndex, object] : llvm::enumerate(objects)) {
      if (object.kind != TALOS_RT_DESIGN_RECORD_PORT)
        continue;
      auto connection = wholePortConnections.find(object.id);
      if (connection == wholePortConnections.end())
        continue;
      if (declaredPortNets.contains(object.id))
        continue;
      const auto &targets = connection->second.sourceIsNet
                                ? canonicalNetTargetIndices
                                : canonicalStorageTargetIndices;
      auto target = targets.find(connection->second.sourceID);
      if (target == targets.end()) {
        design.emitOpError("direct VPI port has no canonical low connection");
        return failure();
      }
      const Record &canonical = objects[target->second];
      if (failed(addAutomaticRelation(
              TableKind::Object, static_cast<uint32_t>(sourceIndex),
              object.vpiKind, TableKind::Object, target->second,
              canonical.vpiKind, VPIAutomaticRelation::DirectPortConnection)))
        return failure();
    }

    // A lexical net declaration replaces the inventory inherited from its
    // physical scope. The flag excludes it from the physical-child fallback.
    for (auto relation : generalRelationDeclarations) {
      auto owner = netInventoryOwner(relation);
      if (!owner || (owner.getVpiKind() != uint32_t(VPIObjectKind::GenScope) &&
                     owner.getVpiKind() != uint32_t(VPIObjectKind::Package)))
        continue;
      auto target = relation.getTarget();
      const auto &refs = target.getKind() == sim::VPIObjectRefKind::Net
                             ? netRefs
                             : netIdentityRefs;
      auto found = refs.find(target.getId().getUInt());
      if (found == refs.end()) {
        relation.emitOpError("lexically owned net was not serialized");
        return failure();
      }
      uint32_t index = found->second.index;
      objects[index].caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
      lexicallyAnchoredObjectIndices.insert(index);
      ImageObjectRef sourceRef = anchorRefs.lookup(owner);
      const ImageObjectRef &targetRef = found->second;
      if (failed(addRelation(relation, sourceRef.table, sourceRef.index,
                             sourceRef.vpiKind, relation.getSelector(),
                             VPITraversalMode::Iterate, targetRef.table,
                             targetRef.index, targetRef.vpiKind,
                             static_cast<uint32_t>(relation.getOrdinal()))))
        return failure();
      if (sourceRef.vpiKind == uint32_t(VPIObjectKind::Package) &&
          failed(addRelation(
              relation, targetRef.table, targetRef.index, targetRef.vpiKind,
              uint32_t(VPIRelationKind::InstanceRel), VPITraversalMode::Handle,
              sourceRef.table, sourceRef.index, sourceRef.vpiKind)))
        return failure();
      serializedNetInventory.insert(relation);
      ++netInventoryOrdinals[{owner, relation.getSelector()}];
    }

    // Emit forward relations in the same deterministic order as the immutable
    // child chain: child scopes by stable ID, followed by objects in the
    // normalized object-table order.
    for (auto [targetIndex, scope] : llvm::enumerate(scopes)) {
      if (!scope.getParent())
        continue;
      uint32_t ownerIndex = scopeIndices.lookup(*scope.getParent());
      sim::SimScopeDeclOp owner = scopes[ownerIndex];
      if ((!generatedInstanceScopes.contains(
               static_cast<uint32_t>(targetIndex)) &&
           failed(addAutomaticRelation(
               TableKind::Scope, ownerIndex, sim::vpiKindForScope(owner),
               TableKind::Scope, static_cast<uint32_t>(targetIndex),
               sim::vpiKindForScope(scope),
               VPIAutomaticRelation::DirectChild))) ||
          failed(addAutomaticRelation(
              TableKind::Scope, static_cast<uint32_t>(targetIndex),
              sim::vpiKindForScope(scope), TableKind::Scope, ownerIndex,
              sim::vpiKindForScope(owner), VPIAutomaticRelation::ParentScope)))
        return failure();
    }
    for (auto [targetIndex, object] : llvm::enumerate(objects)) {
      // Static records use explicit lexical and declaration relations below;
      // their physical owner exists only to keep the pointer-free record
      // reachable and is not necessarily their IEEE lexical owner.
      if (object.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          lexicallyAnchoredObjectIndices.contains(
              static_cast<uint32_t>(targetIndex)))
        continue;
      uint32_t ownerIndex = scopeIndices.lookup(object.scope);
      sim::SimScopeDeclOp owner = scopes[ownerIndex];
      if (failed(addAutomaticRelation(
              TableKind::Scope, ownerIndex, sim::vpiKindForScope(owner),
              TableKind::Object, static_cast<uint32_t>(targetIndex),
              object.vpiKind, VPIAutomaticRelation::DirectChild)) ||
          failed(addAutomaticRelation(
              TableKind::Object, static_cast<uint32_t>(targetIndex),
              object.vpiKind, TableKind::Scope, ownerIndex,
              sim::vpiKindForScope(owner), VPIAutomaticRelation::ParentScope)))
        return failure();
    }
    statementScopeRefs.resize(statements.size());
    for (auto [sourceIndex, entry] : llvm::enumerate(statements)) {
      sim::SimStatementDeclOp statement = entry.declaration;
      TableKind targetTable = TableKind::Scope;
      uint32_t targetIndex = scopeIndices.lookup(statement.getScopeId());
      uint32_t targetKind = sim::vpiKindForScope(scopes[targetIndex]);

      for (std::optional<uint64_t> parentID = statement.getParentId();
           parentID;) {
        uint32_t parentIndex = statementIndices.lookup(*parentID);
        sim::SimStatementDeclOp parent = statements[parentIndex].declaration;
        if (parent.getIsScope()) {
          targetTable = TableKind::Statement;
          targetIndex = parentIndex;
          targetKind = static_cast<uint32_t>(parent.getVpiKind());
          break;
        }
        parentID = parent.getParentId();
      }

      if (targetTable == TableKind::Scope)
        if (auto ownerID = statement.getCodeUnitId()) {
          uint32_t ownerIndex = codeUnitObjectIndices.lookup(*ownerID);
          uint32_t ownerKind = objects[ownerIndex].vpiKind;
          const auto *ownerDescriptor = findVPIObjectKind(ownerKind);
          if (ownerDescriptor && (ownerDescriptor->families &
                                  vpiFamilyMask(VPIObjectFamily::Scope)) != 0) {
            targetTable = TableKind::Object;
            targetIndex = ownerIndex;
            targetKind = ownerKind;
          }
        }

      uint32_t statementKind = statement.getVpiKind();
      if (targetTable == TableKind::Scope) {
        const auto *scopeEdge =
            findVPITraversal(statementKind, uint32_t(VPIRelationKind::ScopeRel),
                             VPITraversalMode::Handle);
        if (scopeEdge &&
            scopeEdge->automaticRelation == VPIAutomaticRelation::ParentScope)
          if (auto lexical = sim::get<sim::metadata::VpiAnchor>(statement)) {
            auto anchor = anchorsBySymbol.lookup(lexical.getValue());
            if (anchor &&
                anchor.getVpiKind() == uint32_t(VPIObjectKind::GenScope) &&
                vpiObjectSetContains(scopeEdge->targets, anchor.getVpiKind())) {
              auto reference = anchorRefs.lookup(anchor);
              targetTable = reference.table;
              targetIndex = reference.index;
              targetKind = reference.vpiKind;
              entry.hasGeneratedScope = true;
            }
          }
      }
      statementScopeRefs[sourceIndex] = {targetTable, targetIndex, targetKind};
      if (failed(addAutomaticRelation(
              TableKind::Statement, static_cast<uint32_t>(sourceIndex),
              statementKind, targetTable, targetIndex, targetKind,
              VPIAutomaticRelation::ParentScope)))
        return failure();
      // IEEE 1800-2023 37.12: discover each real statement scope from
      // the same nearest lexical owner that its vpiScope relation returns.
      if (statement.getIsScope() &&
          failed(addAutomaticRelation(
              targetTable, targetIndex, targetKind, TableKind::Statement,
              sourceIndex, statementKind, VPIAutomaticRelation::DirectChild,
              uint32_t(VPIRelationKind::InternalScopeRel))))
        return failure();
    }
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::orderProceduralVariables() {
  // Automatic and static declarations share source order, while automatic
  // frame inventory retains its independent dense activation-local order.
  struct ProceduralVariable {
    Operation *declaration;
    uint32_t scope, ordinal, object;
  };
  SmallVector<ProceduralVariable> proceduralVariables;
  for (auto [index, binding] : llvm::enumerate(frameLocalBindings)) {
    auto local = localDeclarations[index];
    proceduralVariables.push_back(
        {local, binding.scope,
         local.getSourceOrdinal().value_or(local.getOrdinal()),
         binding.object});
  }
  for (auto [storageID, binding] : staticLocalBindings) {
    auto storage = storageRefs.find(storageID);
    if (storage == storageRefs.end() ||
        storage->second.table != TableKind::Object) {
      binding.emitOpError("static local source storage was not serialized");
      return failure();
    }
    uint32_t scope = 0;
    auto statement = binding.getStatementScopeId();
    if (!tryPackTableIndex(
            statement ? TableKind::Statement : TableKind::Object,
            statement ? statementIndices.lookup(*statement)
                      : codeUnitObjectIndices.lookup(binding.getCodeUnitId()),
            scope))
      return failure();
    proceduralVariables.push_back(
        {binding, scope, binding.getOrdinal(), storage->second.index});
  }
  llvm::sort(proceduralVariables, [](const auto &left, const auto &right) {
    return std::tie(left.scope, left.ordinal) <
           std::tie(right.scope, right.ordinal);
  });
  auto &localSelectorOrdinals = proceduralSelectorOrdinals;
  for (const auto &variable : proceduralVariables) {
    TableKind scopeTable = unpackTableIndexKind(variable.scope);
    uint32_t scopeIndex = unpackTableIndex(variable.scope);
    uint32_t scopeKind = scopeTable == TableKind::Statement
                             ? statements[scopeIndex].declaration.getVpiKind()
                         : scopeTable == TableKind::StaticObject
                             ? staticObjects[scopeIndex].vpiKind
                             : objects[scopeIndex].vpiKind;
    uint32_t kind = objects[variable.object].vpiKind;
    if (failed(addAutomaticRelation(scopeTable, scopeIndex, scopeKind,
                                    TableKind::Object, variable.object, kind,
                                    VPIAutomaticRelation::DirectChild)))
      return failure();
    for (uint32_t selector :
         {static_cast<uint32_t>(VPIRelationKind::VariablesRel),
          static_cast<uint32_t>(VPIObjectKind::RegArray),
          static_cast<uint32_t>(VPIObjectKind::Memory),
          static_cast<uint32_t>(VPIObjectKind::NamedEvent),
          static_cast<uint32_t>(VPIObjectKind::NamedEventArray),
          static_cast<uint32_t>(VPIObjectKind::VirtualInterfaceVar)}) {
      const auto *edge =
          findVPITraversal(scopeKind, selector, VPITraversalMode::Iterate);
      if (scopeKind == static_cast<uint32_t>(VPIObjectKind::ForeachStmt) ||
          !edge || !vpiObjectSetContains(edge->targets, kind) ||
          edge->automaticRelation == VPIAutomaticRelation::DirectChild)
        continue;
      if (failed(addRelation(
              variable.declaration, scopeTable, scopeIndex, scopeKind, selector,
              VPITraversalMode::Iterate, TableKind::Object, variable.object,
              kind, localSelectorOrdinals[{variable.scope, selector}]++)))
        return failure();
    }
    const auto *scopeEdge =
        findVPITraversal(kind, static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                         VPITraversalMode::Handle);
    if (scopeEdge && vpiObjectSetContains(scopeEdge->targets, scopeKind) &&
        failed(addRelation(
            variable.declaration, TableKind::Object, variable.object, kind,
            static_cast<uint32_t>(VPIRelationKind::ScopeRel),
            VPITraversalMode::Handle, scopeTable, scopeIndex, scopeKind)))
      return failure();
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::addLexicalAndTypeRelations() {
  if (includeStatements) {
    auto lookupLexicalOwner = [&](FlatSymbolRefAttr symbol) -> Operation * {
      if (auto found = anchorsBySymbol.find(symbol.getValue());
          found != anchorsBySymbol.end())
        return found->second;
      if (auto found = typespecsBySymbol.find(symbol.getValue());
          found != typespecsBySymbol.end() &&
          (found->second.getOrigin() ==
               sim::VPITypespecOrigin::ClassSpecialization ||
           found->second.getOrigin() == sim::VPITypespecOrigin::BuiltinClass))
        return found->second;
      auto *declaration = SymbolTable::lookupSymbolIn(design, symbol);
      return isa_and_nonnull<sim::SimVPIClassParameterAssignDeclOp>(declaration)
                 ? declaration
                 : nullptr;
    };
    auto lexicalOwnerRef = [&](Operation *owner) {
      if (isa<sim::SimVPIObjectAnchorOp>(owner))
        return anchorRefs.lookup(owner);
      if (isa<sim::SimVPIClassParameterAssignDeclOp>(owner))
        return sourceInheritanceRefs.lookup(owner);
      return typespecRefs.lookup(owner);
    };
    DenseMap<Operation *, DenseMap<int64_t, uint32_t>> sparseArrayOrdinals;
    auto arrayElementOrdinal = [&](sim::SimVPIObjectAnchorOp array,
                                   sim::SimVPIObjectAnchorOp member)
        -> FailureOr<std::optional<uint32_t>> {
      DenseI64ArrayAttr memberIndices = member.getMemberIndicesAttr();
      if (!memberIndices)
        return std::optional<uint32_t>{};
      ArrayRef<int64_t> indices = memberIndices.asArrayRef();
      if (DenseI64ArrayAttr ranges = array.getIndexRangesAttr()) {
        ArrayRef<int64_t> bounds = ranges.asArrayRef();
        if (bounds.size() != indices.size() * 2)
          return member.emitOpError(
              "VPI array member index rank does not match its parent");
        uint64_t flattened = 0;
        for (size_t dimension = 0; dimension != indices.size(); ++dimension) {
          uint64_t ordinal = 0, extent = 0;
          if (!declaredIndexOrdinal(bounds[dimension * 2],
                                    bounds[dimension * 2 + 1],
                                    indices[dimension], ordinal, extent) ||
              ordinal > UINT32_MAX ||
              flattened > (UINT32_MAX - ordinal) / extent)
            return member.emitOpError(
                "VPI array member index cannot be flattened");
          flattened = flattened * extent + ordinal;
        }
        return std::optional<uint32_t>(static_cast<uint32_t>(flattened));
      }
      if (DenseI64ArrayAttr sparse = array.getSparseIndicesAttr()) {
        if (indices.size() != 1)
          return member.emitOpError(
              "generate-scope array member must have one index");
        ArrayRef<int64_t> values = sparse.asArrayRef();
        auto [ordinals, inserted] = sparseArrayOrdinals.try_emplace(array);
        if (inserted)
          for (auto [ordinal, value] : llvm::enumerate(values))
            if (!ordinals->second
                     .try_emplace(value, static_cast<uint32_t>(ordinal))
                     .second)
              return array.emitOpError(
                  "generate-scope array contains duplicate source indices");
        auto found = ordinals->second.find(indices.front());
        if (found == ordinals->second.end())
          return member.emitOpError(
              "generate-scope member index is absent from its parent");
        return std::optional<uint32_t>(found->second);
      }
      return member.emitOpError(
          "indexed VPI member parent has no immutable index metadata");
    };
    llvm::sort(anchors, [](sim::SimVPIObjectAnchorOp left,
                           sim::SimVPIObjectAnchorOp right) {
      StringRef leftParent =
          left.getParentAttr() ? left.getParentAttr().getValue() : StringRef{};
      StringRef rightParent = right.getParentAttr()
                                  ? right.getParentAttr().getValue()
                                  : StringRef{};
      return std::tuple(leftParent, left.getOwnerOrdinal(),
                        left.getInventoryId()) <
             std::tuple(rightParent, right.getOwnerOrdinal(),
                        right.getInventoryId());
    });
    auto lexicalOrdinals = std::move(netInventoryOrdinals);
    DenseMap<uint32_t, uint32_t> rootOrdinals;
    const uint32_t assertionSelector = uint32_t(VPIRelationKind::AssertionRel);
    SmallVector<std::pair<Operation *, ImageObjectRef>> rootAssertions;
    for (sim::SimVPIObjectAnchorOp anchor : anchors) {
      auto parentSymbol = anchor.getParentAttr();
      ImageObjectRef target = anchorRefs.lookup(anchor);
      // The storage that a scope declares was listed with that scope.
      if (target.table == TableKind::Object &&
          objects[target.index].kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
          !lexicallyAnchoredObjectIndices.contains(target.index))
        continue;
      if (auto owner = sim::get<sim::metadata::VpiStatementOwner>(anchor)) {
        auto statement = statementIndices.find(owner.getUInt());
        if (statement == statementIndices.end()) {
          anchor.emitOpError("property specification owner was not serialized");
          return failure();
        }
        auto source = statements[statement->second].declaration;
        if (failed(addRelation(
                anchor, TableKind::Statement, statement->second,
                source.getVpiKind(), uint32_t(VPIObjectKind::PropertySpec),
                VPITraversalMode::Handle, target.table, target.index,
                target.vpiKind)))
          return failure();
        continue;
      }
      const bool propertyInstance =
          target.vpiKind == uint32_t(VPIObjectKind::PropertyInst);
      const bool assertion =
          !propertyInstance &&
          vpiObjectSetContains(VPIObjectSetID::AssertionTargetObjects,
                               target.vpiKind);
      if (assertion)
        rootAssertions.emplace_back(anchor, target);
      // A named package is a root vpiInstance (37.10). Its compilation
      // unit also owns it lexically, so emit both relationships.
      if (!parentSymbol ||
          target.vpiKind == static_cast<uint32_t>(VPIObjectKind::Package)) {
        uint32_t selector = static_cast<uint32_t>(VPIRelationKind::InstanceRel);
        const VPITraversalDescriptor *rootEdge =
            findVPITraversal(0, selector, VPITraversalMode::Iterate);
        if (!rootEdge ||
            !vpiObjectSetContains(rootEdge->targets, target.vpiKind)) {
          selector = target.vpiKind;
          rootEdge = findVPITraversal(0, selector, VPITraversalMode::Iterate);
        }
        if (rootEdge &&
            vpiObjectSetContains(rootEdge->targets, target.vpiKind) &&
            failed(addRelation(anchor, TableKind::Scope,
                               scopeIndices.lookup(rootScope.getId()), 0,
                               selector, VPITraversalMode::Iterate,
                               target.table, target.index, target.vpiKind,
                               rootOrdinals[selector]++)))
          return failure();
        if (!parentSymbol)
          continue;
      }
      Operation *parent = lookupLexicalOwner(parentSymbol);
      if (!parent) {
        anchor.emitOpError(
            "lexical parent was not preserved for serialization");
        return failure();
      }
      ImageObjectRef source = lexicalOwnerRef(parent);
      // The block that declares a named event is a statement, not an anchor
      // (IEEE 1800-2023 37.12). It is the event's scope and lists it.
      Operation *lister = parent;
      auto declaringBlock = [&](Operation *object) -> sim::SimStatementDeclOp {
        auto scope = sim::get<sim::metadata::VpiStatementScope>(object);
        auto statement = scope ? statementIndices.find(scope.getUInt())
                               : statementIndices.end();
        return statement == statementIndices.end()
                   ? sim::SimStatementDeclOp{}
                   : statements[statement->second].declaration;
      };
      auto blockRef = [&](sim::SimStatementDeclOp block) {
        return ImageObjectRef{TableKind::Statement,
                              statementIndices.lookup(block.getId()),
                              static_cast<uint32_t>(block.getVpiKind())};
      };
      sim::SimStatementDeclOp block = declaringBlock(anchor);
      if (block) {
        lister = block;
        source = blockRef(block);
      } else if (sim::has<sim::metadata::VpiStatementScope>(anchor)) {
        anchor.emitOpError("named event block was not serialized");
        return failure();
      }
      if (sim::isVPIAssertionLocal(anchor)) {
        uint32_t selector = uint32_t(VPIRelationKind::VariablesRel);
        if (failed(addRelation(
                anchor, source.table, source.index, source.vpiKind, selector,
                VPITraversalMode::Iterate, target.table, target.index,
                target.vpiKind, lexicalOrdinals[{parent, selector}]++)))
          return failure();
        continue;
      }
      if (target.vpiKind == uint32_t(VPIObjectKind::PropertySpec) ||
          propertyInstance) {
        uint32_t selector = uint32_t(VPIRelationKind::PropertyRel);
        if (source.vpiKind == uint32_t(VPIObjectKind::PropertyDecl))
          selector = uint32_t(VPIObjectKind::PropertySpec);
        else if (source.vpiKind == uint32_t(VPIObjectKind::PropertySpec))
          selector = uint32_t(VPIObjectKind::PropertyExpr);
        if (failed(addRelation(anchor, source.table, source.index,
                               source.vpiKind, selector,
                               VPITraversalMode::Handle, target.table,
                               target.index, target.vpiKind)))
          return failure();
        if (propertyInstance) {
          auto directive = cast<sim::SimVPIObjectAnchorOp>(parent);
          if (source.vpiKind == uint32_t(VPIObjectKind::PropertySpec)) {
            auto owner = directive.getParentAttr();
            directive = owner ? anchorsBySymbol.lookup(owner.getValue())
                              : sim::SimVPIObjectAnchorOp{};
          }
          if (directive &&
              vpiObjectSetContains(VPIObjectSetID::ConcurrentAssertionObjects,
                                   directive.getVpiKind())) {
            rootAssertions.emplace_back(anchor, target);
            uint32_t instance =
                scopeIndices.lookup(anchor.getEnclosingScopeId());
            if (failed(addAutomaticRelation(
                    TableKind::Scope, instance,
                    sim::vpiKindForScope(scopes[instance]), target.table,
                    target.index, target.vpiKind,
                    VPIAutomaticRelation::DirectChild, assertionSelector)))
              return failure();
            auto owner = directive.getParentAttr();
            auto generate = owner ? anchorsBySymbol.lookup(owner.getValue())
                                  : sim::SimVPIObjectAnchorOp{};
            if (generate &&
                generate.getVpiKind() == uint32_t(VPIObjectKind::GenScope)) {
              auto ref = anchorRefs.lookup(generate);
              if (failed(addRelation(
                      anchor, ref.table, ref.index, ref.vpiKind,
                      assertionSelector, VPITraversalMode::Iterate,
                      target.table, target.index, target.vpiKind,
                      lexicalOrdinals[{generate, assertionSelector}]++)))
                return failure();
            }
          }
        }
        continue;
      }
      if (source.vpiKind == uint32_t(VPIObjectKind::UdpDefn) &&
          target.vpiKind == uint32_t(VPIObjectKind::Initial)) {
        if (failed(addRelation(anchor, source.table, source.index,
                               source.vpiKind, target.vpiKind,
                               VPITraversalMode::Handle, target.table,
                               target.index, target.vpiKind)))
          return failure();
        continue;
      }
      if (target.vpiKind == static_cast<uint32_t>(VPIObjectKind::PrimTerm)) {
        if (failed(addRelation(
                anchor, target.table, target.index, target.vpiKind,
                static_cast<uint32_t>(VPIRelationKind::PrimitiveRel),
                VPITraversalMode::Handle, source.table, source.index,
                source.vpiKind)))
          return failure();
      }
      if (target.vpiKind == uint32_t(VPIObjectKind::TchkTerm) &&
          failed(addRelation(anchor, target.table, target.index, target.vpiKind,
                             uint32_t(VPIObjectKind::Tchk),
                             VPITraversalMode::Handle, source.table,
                             source.index, source.vpiKind)))
        return failure();
      if (target.vpiKind == static_cast<uint32_t>(VPIObjectKind::Modport)) {
        uint32_t packed = 0;
        if (source.table != TableKind::Scope ||
            source.vpiKind != static_cast<uint32_t>(VPIObjectKind::Interface) ||
            !tryPackTableIndex(target.table, target.index, packed)) {
          anchor.emitOpError("modport has no physical interface owner");
          return failure();
        }
        modportBindings.push_back(
            {packed, source.index, anchor.getDebugName().str()});
      }
      uint32_t lexicalSelector = target.vpiKind;
      bool packageInterconnect =
          source.vpiKind == uint32_t(VPIObjectKind::Package) &&
          (target.vpiKind == uint32_t(VPIObjectKind::InterconnectNet) ||
           target.vpiKind == uint32_t(VPIObjectKind::InterconnectArray));
      if (packageInterconnect)
        lexicalSelector =
            target.vpiKind == uint32_t(VPIObjectKind::InterconnectArray)
                ? uint32_t(VPIObjectKind::NetArray)
                : uint32_t(VPIObjectKind::Net);
      if (source.vpiKind == static_cast<uint32_t>(VPIObjectKind::GenScope)) {
        if (assertion) {
          lexicalSelector = assertionSelector;
          uint32_t instance = scopeIndices.lookup(anchor.getEnclosingScopeId());
          if (failed(addAutomaticRelation(
                  TableKind::Scope, instance,
                  sim::vpiKindForScope(scopes[instance]), target.table,
                  target.index, target.vpiKind,
                  VPIAutomaticRelation::DirectChild, assertionSelector)))
            return failure();
        } else if (target.vpiKind ==
                   static_cast<uint32_t>(VPIObjectKind::InterconnectNet))
          lexicalSelector = static_cast<uint32_t>(VPIObjectKind::Net);
        else if (target.vpiKind ==
                 static_cast<uint32_t>(VPIObjectKind::InterconnectArray))
          lexicalSelector = static_cast<uint32_t>(VPIObjectKind::NetArray);
      }
      if (source.vpiKind == static_cast<uint32_t>(VPIObjectKind::Package) &&
          vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                               target.vpiKind))
        lexicalSelector = static_cast<uint32_t>(VPIRelationKind::VariablesRel);
      if (source.vpiKind ==
              static_cast<uint32_t>(VPIObjectKind::ClassTypespec) &&
          vpiObjectSetContains(VPIObjectSetID::ParameterIterationObjects,
                               target.vpiKind))
        lexicalSelector = static_cast<uint32_t>(VPIObjectKind::Parameter);
      const VPIIndexedAccessDescriptor *indexed =
          findVPIIndexedAccess(source.vpiKind);
      if (indexed &&
          indexed->accessKind == VPIIndexedAccessKind::RelationElement &&
          indexedVPIResultAllowed(*indexed, target.vpiKind))
        lexicalSelector = indexed->relationSelector;
      const VPITraversalDescriptor *lexicalEdge = findVPITraversal(
          source.vpiKind, lexicalSelector, VPITraversalMode::Iterate);
      // A static named event of a task, function or block (37.27) is listed
      // after the variables and automatic events its scope already lists.
      auto [next, fresh] =
          lexicalOrdinals.try_emplace({lister, lexicalSelector}, 0);
      if (uint32_t scope = 0;
          fresh && tryPackTableIndex(source.table, source.index, scope))
        next->second =
            proceduralSelectorOrdinals.lookup({scope, lexicalSelector});
      uint32_t lexicalOrdinal = next->second++;
      FailureOr<std::optional<uint32_t>> indexedOrdinal =
          std::optional<uint32_t>{};
      if (auto array = dyn_cast<sim::SimVPIObjectAnchorOp>(parent))
        indexedOrdinal = arrayElementOrdinal(array, anchor);
      if (failed(indexedOrdinal))
        return failure();
      if (*indexedOrdinal)
        lexicalOrdinal = **indexedOrdinal;
      if (lexicalEdge &&
          (lexicalEdge->automaticRelation !=
               VPIAutomaticRelation::DirectChild ||
           packageInterconnect) &&
          vpiObjectSetContains(lexicalEdge->targets, target.vpiKind) &&
          failed(addRelation(parent, source.table, source.index, source.vpiKind,
                             lexicalSelector, VPITraversalMode::Iterate,
                             target.table, target.index, target.vpiKind,
                             lexicalOrdinal)))
        return failure();
      if (!packageInterconnect &&
          failed(addAutomaticRelation(
              source.table, source.index, source.vpiKind, target.table,
              target.index, target.vpiKind, VPIAutomaticRelation::DirectChild)))
        return failure();
      if (packageInterconnect &&
          failed(addRelation(anchor, target.table, target.index, target.vpiKind,
                             uint32_t(VPIRelationKind::InstanceRel),
                             VPITraversalMode::Handle, source.table,
                             source.index, source.vpiKind)))
        return failure();
      if (source.vpiKind == static_cast<uint32_t>(VPIObjectKind::GenScope) &&
          vpiObjectSetContains(VPIObjectSetID::DataVariableObjects,
                               target.vpiKind)) {
        // IEEE 1800-2023 37.85 exposes the same storage through the generic
        // variable inventory and the legacy array-variable iteration.
        uint32_t variables =
            static_cast<uint32_t>(VPIRelationKind::VariablesRel);
        if (failed(addRelation(
                anchor, source.table, source.index, source.vpiKind, variables,
                VPITraversalMode::Iterate, target.table, target.index,
                target.vpiKind, lexicalOrdinals[{parent, variables}]++)))
          return failure();
        uint32_t memory = static_cast<uint32_t>(VPIObjectKind::Memory);
        if (target.vpiKind == static_cast<uint32_t>(VPIObjectKind::RegArray) &&
            failed(addRelation(
                anchor, source.table, source.index, source.vpiKind, memory,
                VPITraversalMode::Iterate, target.table, target.index,
                target.vpiKind, lexicalOrdinals[{parent, memory}]++)))
          return failure();
      }
      // A reverse lexical relation may name an effective enclosing object,
      // not the immediate structural parent. For example, an instance-array
      // member and a primitive nested in a generate scope both return their
      // enclosing vpiModule. Derive each such relation from the generated
      // target set and select its nearest matching ancestor.
      auto [parentFirst, parentLast] = automaticEdges(target.vpiKind);
      for (auto edge = parentFirst; edge != parentLast; ++edge) {
        if (edge->mode != VPITraversalMode::Handle ||
            (edge->automaticRelation != VPIAutomaticRelation::ParentScope &&
             edge->automaticRelation != VPIAutomaticRelation::IndexedContainer))
          continue;
        // IEEE 1800-2023 37.39 detail 1. vpiModule does not escape an
        // interface that owns the specify block.
        if (target.vpiKind == uint32_t(VPIObjectKind::ModPath) &&
            edge->selector == uint32_t(VPIObjectKind::Module) &&
            source.vpiKind == uint32_t(VPIObjectKind::Interface))
          continue;
        Operation *ancestor = parent;
        sim::SimStatementDeclOp enclosing = block;
        while (ancestor) {
          // An element of a named event array is in the array's block.
          ImageObjectRef ancestorRef =
              enclosing && vpiObjectSetContains(
                               edge->targets, uint32_t(enclosing.getVpiKind()))
                  ? blockRef(enclosing)
                  : lexicalOwnerRef(ancestor);
          if (vpiObjectSetContains(edge->targets, ancestorRef.vpiKind)) {
            if (failed(addRelation(anchor, target.table, target.index,
                                   target.vpiKind, edge->selector,
                                   VPITraversalMode::Handle, ancestorRef.table,
                                   ancestorRef.index, ancestorRef.vpiKind)))
              return failure();
            break;
          }
          FlatSymbolRefAttr ancestorParent;
          if (auto object = dyn_cast<sim::SimVPIObjectAnchorOp>(ancestor))
            ancestorParent = object.getParentAttr();
          else if (isa<sim::SimVPIClassParameterAssignDeclOp>(ancestor))
            break;
          else
            ancestorParent =
                cast<sim::SimVPITypespecDeclOp>(ancestor).getOwnerAttr();
          if (!ancestorParent)
            break;
          Operation *next = lookupLexicalOwner(ancestorParent);
          if (!next) {
            ancestor->emitOpError(
                "lexical ancestor was not preserved for serialization");
            return failure();
          }
          enclosing = declaringBlock(ancestor);
          ancestor = next;
        }
      }
    }

    for (auto [index, entry] : llvm::enumerate(statements)) {
      auto statement = entry.declaration;
      uint32_t kind = statement.getVpiKind();
      if (!vpiObjectSetContains(VPIObjectSetID::AssertionTargetObjects, kind))
        continue;
      ImageObjectRef target{TableKind::Statement, static_cast<uint32_t>(index),
                            kind};
      rootAssertions.emplace_back(statement, target);
      uint32_t scope = scopeIndices.lookup(statement.getScopeId());
      ImageObjectRef instance{TableKind::Scope, scope,
                              sim::vpiKindForScope(scopes[scope])};
      if (auto ownerSymbol = sim::get<sim::metadata::VpiAnchor>(statement)) {
        Operation *owner = lookupLexicalOwner(ownerSymbol);
        if (!owner) {
          statement.emitOpError("assertion lexical owner was not serialized");
          return failure();
        }
        ImageObjectRef lexical = lexicalOwnerRef(owner);
        if (lexical.vpiKind == uint32_t(VPIObjectKind::Package)) {
          instance = lexical;
          // Packages and compilation units share the same physical root.
          // Keep a reverse edge only where the statement's scope cannot
          // identify the package instance.
          if (statement.getScopeId() == rootScope.getId() &&
              !explicitStatementInstances.contains(statement.getId()) &&
              failed(addRelation(statement, target.table, target.index, kind,
                                 instanceSelector, VPITraversalMode::Handle,
                                 instance.table, instance.index,
                                 instance.vpiKind)))
            return failure();
        } else if (failed(addRelation(
                       statement, lexical.table, lexical.index, lexical.vpiKind,
                       assertionSelector, VPITraversalMode::Iterate,
                       target.table, target.index, kind,
                       lexicalOrdinals[{owner, assertionSelector}]++))) {
          return failure();
        }
      }
      if (failed(addAutomaticRelation(
              instance.table, instance.index, instance.vpiKind, target.table,
              target.index, kind, VPIAutomaticRelation::DirectChild,
              assertionSelector)))
        return failure();
    }
    // IEEE 1800-2023 39.3.1. The design-wide inventory refers to the same
    // records as instance and statement traversal. Packed index order makes
    // duplicate targets detectable in one pass with no extra memory.
    llvm::sort(rootAssertions, [](const auto &left, const auto &right) {
      return std::tie(left.second.table, left.second.index) <
             std::tie(right.second.table, right.second.index);
    });
    for (auto [ordinal, entry] : llvm::enumerate(rootAssertions)) {
      const auto &[declaration, target] = entry;
      if (failed(addRelation(declaration, TableKind::Scope,
                             scopeIndices.lookup(rootScope.getId()), 0,
                             assertionSelector, VPITraversalMode::Iterate,
                             target.table, target.index, target.vpiKind,
                             static_cast<uint32_t>(ordinal))))
        return failure();
    }

    llvm::sort(typespecs, [](sim::SimVPITypespecDeclOp left,
                             sim::SimVPITypespecDeclOp right) {
      return left.getId() < right.getId();
    });
    DenseMap<Operation *, uint32_t> typedefOrdinals, interfaceTypespecOrdinals;

    llvm::sort(nettypes, [](sim::SimVPINettypeDeclOp left,
                            sim::SimVPINettypeDeclOp right) {
      return left.getId() < right.getId();
    });
    DenseMap<Operation *, uint32_t> nettypeOrdinals;
    for (sim::SimVPINettypeDeclOp nettype : nettypes) {
      Operation *owner = lookupLexicalOwner(nettype.getOwnerAttr());
      if (!owner) {
        nettype.emitOpError("VPI nettype owner was not preserved");
        return failure();
      }
      ImageObjectRef ownerRef = lexicalOwnerRef(owner);
      ImageObjectRef nettypeRef = nettypeRefs.lookup(nettype);
      if (failed(addRelation(
              owner, ownerRef.table, ownerRef.index, ownerRef.vpiKind,
              static_cast<uint32_t>(VPIRelationKind::NetTypedefRel),
              VPITraversalMode::Iterate, nettypeRef.table, nettypeRef.index,
              nettypeRef.vpiKind, nettypeOrdinals[owner]++)))
        return failure();
      // Named packages and compilation units share the physical design root.
      // Only those owners need an explicit reverse relation.
      if (ownerRef.vpiKind == uint32_t(VPIObjectKind::Package) &&
          failed(addRelation(
              nettype, nettypeRef.table, nettypeRef.index, nettypeRef.vpiKind,
              uint32_t(VPIRelationKind::InstanceRel), VPITraversalMode::Handle,
              ownerRef.table, ownerRef.index, ownerRef.vpiKind)))
        return failure();
      if (FlatSymbolRefAttr alias = nettype.getDirectAliasAttr()) {
        auto target = nettypesBySymbol.find(alias.getValue());
        if (target == nettypesBySymbol.end()) {
          nettype.emitOpError("VPI direct nettype alias was not serialized");
          return failure();
        }
        ImageObjectRef targetRef = nettypeRefs.lookup(target->second);
        if (failed(addRelation(
                nettype, nettypeRef.table, nettypeRef.index, nettypeRef.vpiKind,
                static_cast<uint32_t>(VPIRelationKind::NetTypedefAliasRel),
                VPITraversalMode::Handle, targetRef.table, targetRef.index,
                targetRef.vpiKind)))
          return failure();
      }
      if (FlatSymbolRefAttr resolver = nettype.getResolutionFunctionAttr()) {
        auto target = anchorsBySymbol.find(resolver.getValue());
        if (target == anchorsBySymbol.end()) {
          nettype.emitOpError("VPI nettype resolver was not serialized");
          return failure();
        }
        ImageObjectRef targetRef = anchorRefs.lookup(target->second);
        if (failed(addRelation(nettype, nettypeRef.table, nettypeRef.index,
                               nettypeRef.vpiKind,
                               static_cast<uint32_t>(VPIRelationKind::WithRel),
                               VPITraversalMode::Handle, targetRef.table,
                               targetRef.index, targetRef.vpiKind)))
          return failure();
      }
    }

    DenseMap<Operation *, uint32_t> classSpecializationOrdinals;
    DenseMap<Operation *, sim::SimVPITypespecDeclOp> enumAliasTargets;
    for (sim::SimVPITypespecDeclOp typespec : typespecs) {
      Operation *owner = nullptr;
      ImageObjectRef ownerRef;
      if (auto statementID = typespec.getStatementScopeId()) {
        auto found = statementIndices.find(*statementID);
        if (found != statementIndices.end()) {
          auto statement = statements[found->second].declaration;
          owner = statement;
          ownerRef = {TableKind::Statement, found->second,
                      statement.getVpiKind()};
        }
      } else {
        owner = lookupLexicalOwner(typespec.getOwnerAttr());
        if (owner)
          ownerRef = lexicalOwnerRef(owner);
      }
      if (!owner) {
        typespec.emitOpError("VPI typespec owner was not preserved");
        return failure();
      }
      ImageObjectRef typespecRef = typespecRefs.lookup(typespec);
      if (typespec.getOrigin() == sim::VPITypespecOrigin::ClassSpecialization) {
        uint32_t ordinal = classSpecializationOrdinals[owner]++;
        if (failed(addRelation(
                typespec, ownerRef.table, ownerRef.index, ownerRef.vpiKind,
                static_cast<uint32_t>(VPIObjectKind::ClassTypespec),
                VPITraversalMode::Iterate, typespecRef.table, typespecRef.index,
                typespecRef.vpiKind, ordinal)) ||
            failed(addRelation(typespec, typespecRef.table, typespecRef.index,
                               typespecRef.vpiKind,
                               static_cast<uint32_t>(VPIObjectKind::ClassDefn),
                               VPITraversalMode::Handle, ownerRef.table,
                               ownerRef.index, ownerRef.vpiKind)) ||
            failed(addRelation(typespec, typespecRef.table, typespecRef.index,
                               typespecRef.vpiKind,
                               static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                               VPITraversalMode::Handle, ownerRef.table,
                               ownerRef.index, ownerRef.vpiKind)))
          return failure();
      } else if (typespec.getOrigin() == sim::VPITypespecOrigin::Typedef) {
        uint32_t ordinal = typedefOrdinals[owner]++;
        if (failed(addRelation(
                owner, ownerRef.table, ownerRef.index, ownerRef.vpiKind,
                static_cast<uint32_t>(VPIRelationKind::TypedefRel),
                VPITraversalMode::Iterate, typespecRef.table, typespecRef.index,
                typespecRef.vpiKind, ordinal)))
          return failure();
      } else if (typespec.getOrigin() == sim::VPITypespecOrigin::Interface) {
        if (failed(addRelation(
                owner, ownerRef.table, ownerRef.index, ownerRef.vpiKind,
                static_cast<uint32_t>(VPIObjectKind::Typespec),
                VPITraversalMode::Iterate, typespecRef.table, typespecRef.index,
                typespecRef.vpiKind, interfaceTypespecOrdinals[owner]++)))
          return failure();
      }

      if (const VPITraversalDescriptor *instanceEdge = findVPITraversal(
              typespecRef.vpiKind,
              static_cast<uint32_t>(VPIRelationKind::InstanceRel),
              VPITraversalMode::Handle);
          instanceEdge &&
          vpiObjectSetContains(instanceEdge->targets, ownerRef.vpiKind) &&
          failed(
              addRelation(typespec, typespecRef.table, typespecRef.index,
                          typespecRef.vpiKind,
                          static_cast<uint32_t>(VPIRelationKind::InstanceRel),
                          VPITraversalMode::Handle, ownerRef.table,
                          ownerRef.index, ownerRef.vpiKind)))
        return failure();

      ArrayAttr aliases = typespec.getTargetType().getTypedefAliases();
      if (!aliases || aliases.empty())
        continue;
      size_t aliasIndex = 0;
      auto firstAlias = cast<SymbolRefAttr>(aliases[0]);
      if (firstAlias.getRootReference() == typespec.getSymNameAttr())
        aliasIndex = 1;
      if (aliasIndex == aliases.size())
        continue;
      auto alias = cast<SymbolRefAttr>(aliases[aliasIndex]);
      auto target = typespecsBySymbol.find(alias.getRootReference().getValue());
      if (target == typespecsBySymbol.end()) {
        typespec.emitOpError("VPI typedef alias target was not preserved");
        return failure();
      }
      ImageObjectRef targetRef = typespecRefs.lookup(target->second);
      if (typespecRef.vpiKind == uint32_t(VPIObjectKind::EnumTypespec))
        enumAliasTargets[typespec] = target->second;
      if (failed(addRelation(
              typespec, typespecRef.table, typespecRef.index,
              typespecRef.vpiKind,
              static_cast<uint32_t>(VPIRelationKind::TypedefAliasRel),
              VPITraversalMode::Handle, targetRef.table, targetRef.index,
              targetRef.vpiKind)))
        return failure();
    }

    auto sourceSymbolRef = [&](FlatSymbolRefAttr symbol) -> ImageObjectRef {
      if (auto source = sourceInheritanceBySymbol.lookup(symbol.getValue()))
        return sourceInheritanceRefs.lookup(source);
      if (auto anchor = anchorsBySymbol.lookup(symbol.getValue()))
        return anchorRefs.lookup(anchor);
      if (auto typespec = typespecsBySymbol.lookup(symbol.getValue()))
        return typespecRefs.lookup(typespec);
      if (auto alias = unresolvedAliasesBySymbol.lookup(symbol.getValue()))
        return unresolvedAliasRefs.lookup(alias);
      llvm_unreachable(
          "verified source inheritance reference was not serialized");
    };
    auto inheritanceRelation = [&](Operation *declaration, ImageObjectRef from,
                                   uint32_t selector, VPITraversalMode mode,
                                   ImageObjectRef to, uint32_t ordinal = 0) {
      return addRelation(declaration, from.table, from.index, from.vpiKind,
                         selector, mode, to.table, to.index, to.vpiKind,
                         ordinal);
    };
    llvm::DenseMap<Attribute, sim::SimVPIClassExtendsDeclOp>
        sourceExtendsByOwner;
    for (Operation *declaration : sourceInheritance)
      if (auto clause = dyn_cast<sim::SimVPIClassExtendsDeclOp>(declaration))
        sourceExtendsByOwner[clause.getOwnerAttr()] = clause;
    auto originalHandleTarget = [&](FlatSymbolRefAttr source,
                                    uint32_t selector) {
      for (auto relation : generalRelationDeclarations)
        if (relation.getSource().getKind() == sim::VPIObjectRefKind::Symbol &&
            relation.getSource().getSymbol() == source &&
            relation.getSelector() == selector &&
            relation.getMode() == sim::VPIRelationMode::Handle &&
            relation.getTarget().getKind() == sim::VPIObjectRefKind::Symbol)
          return relation.getTarget().getSymbol();
      return FlatSymbolRefAttr{};
    };
    for (Operation *declaration : sourceInheritance) {
      ImageObjectRef self = sourceInheritanceRefs.lookup(declaration);
      if (auto type =
              dyn_cast<sim::SimVPILexicalClassTypespecDeclOp>(declaration)) {
        if (failed(inheritanceRelation(
                type, self, static_cast<uint32_t>(VPIObjectKind::ClassDefn),
                VPITraversalMode::Handle,
                sourceSymbolRef(type.getDefinitionAttr()))) ||
            failed(inheritanceRelation(
                type, self, static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                VPITraversalMode::Handle,
                sourceSymbolRef(type.getOwnerAttr()))))
          return failure();
        uint32_t parameterOrdinal = 0;
        for (auto parameter : anchors) {
          if (parameter.getParentAttr() != type.getDefinitionAttr() ||
              !vpiObjectSetContains(VPIObjectSetID::ParameterIterationObjects,
                                    parameter.getVpiKind()))
            continue;
          if (failed(inheritanceRelation(
                  type, self, static_cast<uint32_t>(VPIObjectKind::Parameter),
                  VPITraversalMode::Iterate, anchorRefs.lookup(parameter),
                  parameterOrdinal++)))
            return failure();
        }
        FlatSymbolRefAttr inheritedType;
        if (auto base = sourceExtendsByOwner.lookup(type.getDefinitionAttr()))
          inheritedType = base.getBaseTypespecAttr();
        else if (auto clause = originalHandleTarget(
                     type.getDefinitionAttr(),
                     static_cast<uint32_t>(VPIRelationKind::ExtendsRel)))
          inheritedType = originalHandleTarget(
              clause, static_cast<uint32_t>(VPIObjectKind::ClassTypespec));
        if (inheritedType &&
            failed(inheritanceRelation(
                type, self, static_cast<uint32_t>(VPIRelationKind::ExtendsRel),
                VPITraversalMode::Handle, sourceSymbolRef(inheritedType))))
          return failure();
      } else if (auto clause =
                     dyn_cast<sim::SimVPIClassExtendsDeclOp>(declaration)) {
        auto owner = sourceSymbolRef(clause.getOwnerAttr());
        if (failed(inheritanceRelation(
                clause, owner,
                static_cast<uint32_t>(VPIRelationKind::ExtendsRel),
                VPITraversalMode::Handle, self)) ||
            failed(inheritanceRelation(
                clause, self, static_cast<uint32_t>(VPIObjectKind::ClassDefn),
                VPITraversalMode::Handle, owner)))
          return failure();
        if (auto base = clause.getBaseTypespecAttr())
          if (failed(inheritanceRelation(
                  clause, self,
                  static_cast<uint32_t>(VPIObjectKind::ClassTypespec),
                  VPITraversalMode::Handle, sourceSymbolRef(base))))
            return failure();
      } else if (auto assignment =
                     dyn_cast<sim::SimVPIClassParameterAssignDeclOp>(
                         declaration)) {
        auto parameter = sourceSymbolRef(assignment.getParameterAttr());
        if (failed(inheritanceRelation(
                assignment, sourceSymbolRef(assignment.getOwnerAttr()),
                static_cast<uint32_t>(VPIObjectKind::ParamAssign),
                VPITraversalMode::Iterate, self, assignment.getOrdinal())) ||
            failed(inheritanceRelation(
                assignment, self,
                static_cast<uint32_t>(VPIRelationKind::LhsRel),
                VPITraversalMode::Handle, parameter)) ||
            failed(inheritanceRelation(
                assignment, self,
                static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                VPITraversalMode::Handle,
                sourceSymbolRef(assignment.getOwnerAttr()))))
          return failure();
        if (auto rhs = assignment.getRhsAttr()) {
          if (failed(inheritanceRelation(
                  assignment, self,
                  static_cast<uint32_t>(VPIRelationKind::RhsRel),
                  VPITraversalMode::Handle, sourceSymbolRef(rhs))))
            return failure();
        }
        if (assignment.getRhsAttr() || assignment.getUnavailableRhsAttr())
          continue;
        for (auto relation : generalRelationDeclarations)
          if (relation.getSource().getKind() == sim::VPIObjectRefKind::Symbol &&
              relation.getSource().getSymbol() ==
                  assignment.getParameterAttr() &&
              relation.getSelector() ==
                  static_cast<uint32_t>(VPIRelationKind::ExprRel) &&
              relation.getMode() == sim::VPIRelationMode::Handle) {
            if (relation.getTarget().getKind() !=
                sim::VPIObjectRefKind::Symbol) {
              assignment.emitOpError(
                  "original parameter default must preserve symbolic identity");
              return failure();
            }
            if (failed(inheritanceRelation(
                    assignment, self,
                    static_cast<uint32_t>(VPIRelationKind::RhsRel),
                    VPITraversalMode::Handle,
                    sourceSymbolRef(relation.getTarget().getSymbol()))))
              return failure();
          }
      }
    }

    llvm::sort(unresolvedAliases, [](auto left, auto right) {
      return left.getId() < right.getId();
    });
    for (auto alias : unresolvedAliases) {
      Operation *owner = lookupLexicalOwner(alias.getOwnerAttr());
      ImageObjectRef ownerRef = lexicalOwnerRef(owner);
      ImageObjectRef aliasRef = unresolvedAliasRefs.lookup(alias);
      ImageObjectRef targetRef{};
      if (auto target = unresolvedAliasesBySymbol.lookup(alias.getTarget()))
        targetRef = unresolvedAliasRefs.lookup(target);
      else
        targetRef =
            anchorRefs.lookup(anchorsBySymbol.lookup(alias.getTarget()));
      if (failed(addRelation(
              alias, ownerRef.table, ownerRef.index, ownerRef.vpiKind,
              static_cast<uint32_t>(VPIRelationKind::TypedefRel),
              VPITraversalMode::Iterate, aliasRef.table, aliasRef.index,
              aliasRef.vpiKind, typedefOrdinals[owner]++)) ||
          failed(addRelation(
              alias, aliasRef.table, aliasRef.index, aliasRef.vpiKind,
              static_cast<uint32_t>(VPIRelationKind::TypedefAliasRel),
              VPITraversalMode::Handle, targetRef.table, targetRef.index,
              targetRef.vpiKind)) ||
          failed(addRelation(alias, aliasRef.table, aliasRef.index,
                             aliasRef.vpiKind,
                             static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                             VPITraversalMode::Handle, ownerRef.table,
                             ownerRef.index, ownerRef.vpiKind)))
        return failure();
    }

    llvm::sort(enumConstants, [](sim::SimVPIEnumConstDeclOp left,
                                 sim::SimVPIEnumConstDeclOp right) {
      return std::tuple(left.getEnumTypespecAttr().getValue(),
                        left.getOrdinal(), left.getId()) <
             std::tuple(right.getEnumTypespecAttr().getValue(),
                        right.getOrdinal(), right.getId());
    });
    DenseMap<Operation *, SmallVector<sim::SimVPIEnumConstDeclOp>>
        membersByEnum;
    auto addEnumMember = [&](sim::SimVPITypespecDeclOp owner,
                             sim::SimVPIEnumConstDeclOp member) {
      ImageObjectRef ownerRef = typespecRefs.lookup(owner);
      uint32_t targetIndex = objectIndices.lookup(member);
      return addRelation(owner, ownerRef.table, ownerRef.index,
                         ownerRef.vpiKind, uint32_t(VPIObjectKind::EnumConst),
                         VPITraversalMode::Iterate, TableKind::Object,
                         targetIndex, objects[targetIndex].vpiKind,
                         member.getOrdinal());
    };
    for (sim::SimVPIEnumConstDeclOp enumConstant : enumConstants) {
      auto owner =
          typespecsBySymbol.find(enumConstant.getEnumTypespecAttr().getValue());
      ImageObjectRef ownerRef = typespecRefs.lookup(owner->second);
      uint32_t targetIndex = objectIndices.lookup(enumConstant);
      uint32_t targetKind = objects[targetIndex].vpiKind;
      membersByEnum[owner->second].push_back(enumConstant);
      if (failed(addEnumMember(owner->second, enumConstant)) ||
          failed(addRelation(enumConstant, TableKind::Object, targetIndex,
                             targetKind,
                             static_cast<uint32_t>(VPIObjectKind::EnumTypespec),
                             VPITraversalMode::Handle, ownerRef.table,
                             ownerRef.index, ownerRef.vpiKind)))
        return failure();
    }
    // The alias retains its declaration identity. Its enumerators are the
    // same objects as those of the aliased type (LRM lines 67945–67950 and
    // 67998–68009).
    for (auto owner : typespecs) {
      auto target = enumAliasTargets.lookup(owner);
      if (!target)
        continue;
      llvm::SmallDenseSet<Operation *, 4> visited{owner};
      while (!membersByEnum.contains(target)) {
        if (!visited.insert(target).second) {
          owner.emitOpError("cyclic enum typedef alias");
          return failure();
        }
        auto next = enumAliasTargets.find(target);
        if (next == enumAliasTargets.end())
          break;
        target = next->second;
      }
      auto members = membersByEnum.find(target);
      if (members == membersByEnum.end())
        continue;
      for (auto member : members->second)
        if (failed(addEnumMember(owner, member)))
          return failure();
    }

    auto addDeclaredTypespec = [&](Operation *identity,
                                   ImageObjectRef source) -> LogicalResult {
      sim::VPITypeSemanticsAttr semantic;
      if (auto storage = dyn_cast_if_present<sim::SimStorageDeclOp>(identity))
        semantic = storage.getVpiTypeAttr();
      else if (auto net = dyn_cast_if_present<sim::SimNetDeclOp>(identity))
        semantic = net.getVpiTypeAttr();
      else if (auto netIdentity =
                   dyn_cast_if_present<sim::SimVPINetIdentityDeclOp>(identity))
        semantic = netIdentity.getVpiTypeAttr();
      else if (auto port = dyn_cast_if_present<sim::SimPortDeclOp>(identity))
        semantic = port.getVpiTypeAttr();
      else if (auto nettype =
                   dyn_cast_if_present<sim::SimVPINettypeDeclOp>(identity))
        semantic = nettype.getTargetType();
      else if (auto member =
                   dyn_cast_if_present<sim::SimVPIClassMemberDeclOp>(identity))
        semantic = member.getVpiType();
      else if (auto local =
                   dyn_cast_if_present<sim::SimVPILocalDeclOp>(identity))
        semantic = local.getVpiType();
      else if (auto anchor =
                   dyn_cast_if_present<sim::SimVPIObjectAnchorOp>(identity))
        semantic = anchor.getVpiTypeAttr();
      if (!semantic)
        semantic = eventArraySemantics.lookup(identity);
      if (!semantic)
        return success();
      FlatSymbolRefAttr declaredNettype;
      if (auto net = dyn_cast_if_present<sim::SimNetDeclOp>(identity))
        declaredNettype = net.getNettypeAttr();
      else if (auto netIdentity =
                   dyn_cast_if_present<sim::SimVPINetIdentityDeclOp>(identity))
        declaredNettype = netIdentity.getNettypeAttr();
      if (declaredNettype) {
        auto target = nettypesBySymbol.find(declaredNettype.getValue());
        if (target == nettypesBySymbol.end()) {
          return identity->emitError("VPI nettype target was not serialized");
        }
        ImageObjectRef targetRef = nettypeRefs.lookup(target->second);
        if (failed(addRelation(identity, source.table, source.index,
                               source.vpiKind,
                               static_cast<uint32_t>(VPIObjectKind::Typespec),
                               VPITraversalMode::Handle, targetRef.table,
                               targetRef.index, targetRef.vpiKind)))
          return failure();
        return success();
      }
      SymbolRefAttr reference;
      if (ArrayAttr aliases = semantic.getTypedefAliases();
          aliases && !aliases.empty())
        reference = cast<SymbolRefAttr>(aliases[0]);
      else if (semantic.getKind() == sim::VPITypeKind::VirtualInterface)
        reference = semantic.getSymbol();
      sim::SimVPITypespecDeclOp targetTypespec;
      if (reference) {
        auto target =
            typespecsBySymbol.find(reference.getRootReference().getValue());
        if (target == typespecsBySymbol.end()) {
          return identity->emitError("VPI typespec target was not preserved");
        }
        targetTypespec = target->second;
      } else if (semantic.getKind() == sim::VPITypeKind::Enum) {
        auto sourceTypeIdentity =
            sim::get<sim::metadata::VpiSourceTypeIdentity>(identity);
        if (!sourceTypeIdentity) {
          return identity->emitError(
              "anonymous enum VPI value has no source type identity");
        }
        targetTypespec = anonymousTypespecsByIdentity.lookup(
            sourceTypeIdentity.getValue().getZExtValue());
        if (!targetTypespec) {
          return identity->emitError(
              "anonymous enum VPI value has no matching typespec identity");
        }
      }
      if (!targetTypespec)
        return success();
      ImageObjectRef targetRef = typespecRefs.lookup(targetTypespec);
      return addRelation(identity, source.table, source.index, source.vpiKind,
                         static_cast<uint32_t>(VPIObjectKind::Typespec),
                         VPITraversalMode::Handle, targetRef.table,
                         targetRef.index, targetRef.vpiKind);
    };
    for (auto [index, object] : llvm::enumerate(objects))
      if (failed(addDeclaredTypespec(
              object.identity, {TableKind::Object, static_cast<uint32_t>(index),
                                object.vpiKind})))
        return failure();
    for (auto [index, object] : llvm::enumerate(staticObjects))
      if (failed(addDeclaredTypespec(
              object.identity, {TableKind::StaticObject,
                                static_cast<uint32_t>(index), object.vpiKind})))
        return failure();
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::bindClassMembersAndDispatch() {
  auto memberOwnerRef = [&](FlatSymbolRefAttr owner) -> ImageObjectRef {
    if (auto found = anchorsBySymbol.find(owner.getValue());
        found != anchorsBySymbol.end())
      return anchorRefs.lookup(found->second);
    return typespecRefs.lookup(typespecsBySymbol.lookup(owner.getValue()));
  };
  auto appendMemberBinding =
      [&](Operation *operation, ImageObjectRef member, ImageObjectRef owner,
          FlatSymbolRefAttr classSymbol, bool isStatic, bool isMethod,
          uint64_t byteOffset, uint64_t eventID,
          std::optional<uint64_t> storageID, StringRef name) -> LogicalResult {
    auto declaration =
        classMemberSymbols.lookupNearestSymbolFrom<sim::SimClassDeclOp>(
            operation, classSymbol);
    ClassMemberBindingRecord binding{};
    binding.storage = UINT32_MAX;
    binding.byteOffset = byteOffset;
    binding.eventID = eventID;
    binding.name = name.str();
    binding.flags = static_cast<uint32_t>(isStatic) |
                    (static_cast<uint32_t>(isMethod) << 1);
    if (!declaration ||
        !tryPackTableIndex(member.table, member.index, binding.member) ||
        !tryPackTableIndex(owner.table, owner.index, binding.owner))
      return operation->emitError("class member identity was not serialized");
    binding.classID = declaration.getId();
    if (storageID) {
      auto storage = storageRefs.find(*storageID);
      if (storage == storageRefs.end() ||
          !tryPackTableIndex(storage->second.table, storage->second.index,
                             binding.storage))
        return operation->emitError(
            "static class member storage was not serialized");
    }
    classMemberBindings.push_back(binding);
    return success();
  };
  llvm::sort(classMembers, [&](auto left, auto right) {
    auto ordinal = [&](auto member) -> uint64_t {
      auto field = classMemberFields.lookup(member);
      return field ? field.getOrdinal() : member.getId();
    };
    return std::make_tuple(left.getOwner(), ordinal(left), left.getId()) <
           std::make_tuple(right.getOwner(), ordinal(right), right.getId());
  });
  DenseMap<std::pair<uint32_t, uint32_t>, uint32_t> memberOrdinals;
  for (sim::SimVPIClassMemberDeclOp member : classMembers) {
    auto field = classMemberFields.lookup(member);
    ImageObjectRef source = memberOwnerRef(member.getOwnerAttr());
    ImageObjectRef target = classMemberRefs.lookup(member);
    uint32_t packedOwner = 0;
    if (!tryPackTableIndex(source.table, source.index, packedOwner))
      return failure();
    if (field && !field.getIsStatic() && !field.getOffset()) {
      member.emitOpError("class field layout was not materialized");
      return failure();
    }
    if (field &&
        failed(appendMemberBinding(
            member, target, source, field.getOwnerAttr(), field.getIsStatic(),
            false, field.getOffset().value_or(UINT64_MAX),
            member.getStaticEvent().value_or(UINT64_MAX),
            member.getStaticStorage(), member.getDebugName())))
      return failure();
    if (failed(addAutomaticRelation(source.table, source.index, source.vpiKind,
                                    target.table, target.index, target.vpiKind,
                                    VPIAutomaticRelation::DirectChild)))
      return failure();
    for (uint32_t selector :
         {static_cast<uint32_t>(VPIRelationKind::VariablesRel),
          static_cast<uint32_t>(VPIObjectKind::RegArray),
          static_cast<uint32_t>(VPIObjectKind::Memory),
          static_cast<uint32_t>(VPIObjectKind::NamedEvent),
          static_cast<uint32_t>(VPIObjectKind::NamedEventArray),
          static_cast<uint32_t>(VPIObjectKind::VirtualInterfaceVar)}) {
      auto *edge =
          findVPITraversal(source.vpiKind, selector, VPITraversalMode::Iterate);
      if (!edge || !vpiObjectSetContains(edge->targets, target.vpiKind))
        continue;
      if (edge->automaticRelation == VPIAutomaticRelation::DirectChild)
        continue;
      if (failed(addRelation(member, source.table, source.index, source.vpiKind,
                             selector, VPITraversalMode::Iterate, target.table,
                             target.index, target.vpiKind,
                             memberOrdinals[{packedOwner, selector}]++)))
        return failure();
    }
    const auto *scopeEdge = findVPITraversal(
        target.vpiKind, static_cast<uint32_t>(VPIRelationKind::ScopeRel),
        VPITraversalMode::Handle);
    if (scopeEdge && vpiObjectSetContains(scopeEdge->targets, source.vpiKind) &&
        failed(addRelation(member, target.table, target.index, target.vpiKind,
                           static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                           VPITraversalMode::Handle, source.table, source.index,
                           source.vpiKind)))
      return failure();
  }
  for (sim::SimVPIObjectAnchorOp anchor : anchors) {
    if (!anchor.getClassMethodAttr())
      continue;
    auto method =
        classMemberSymbols.lookupNearestSymbolFrom<sim::SimClassMethodDeclOp>(
            anchor, anchor.getClassMethodAttr());
    if (!method || !anchor.getParentAttr() ||
        failed(appendMemberBinding(anchor, anchorRefs.lookup(anchor),
                                   memberOwnerRef(anchor.getParentAttr()),
                                   method.getOwnerAttr(), method.getIsStatic(),
                                   true, UINT64_MAX, UINT64_MAX, std::nullopt,
                                   anchor.getDebugName())))
      return failure();
  }
  llvm::sort(classMemberBindings, [](const auto &left, const auto &right) {
    return left.member < right.member;
  });

  if (!classCallDispatchDeclarations.empty()) {
    // Preserve authoritative direct declarations as well as the resolved pairs.
    // The reader recomputes effective dispatch, including pure overrides and
    // interface lowest-slot selection, instead of trusting a target whitelist.
    analysis::ClassDispatchAnalysis dispatchAnalysis(design);
    SymbolTableCollection symbols;
    DenseMap<uint32_t, uint64_t> reflectedMethodOwners;
    for (const auto &member : classMemberBindings)
      if ((member.flags & 2) &&
          unpackTableIndexKind(member.member) == TableKind::Object)
        reflectedMethodOwners.try_emplace(unpackTableIndex(member.member),
                                          member.classID);
    auto reflectedCodeUnit =
        [&](sim::SimClassMethodDeclOp method) -> std::optional<uint32_t> {
      auto implementation = method.getImplementationAttr();
      if (!implementation)
        return std::nullopt;
      auto function = symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
          method, implementation);
      if (!function || !function.getCodeUnitId())
        return std::nullopt;
      auto unit = codeUnitObjectIndices.find(*function.getCodeUnitId());
      if (unit == codeUnitObjectIndices.end())
        return std::nullopt;
      auto owner = reflectedMethodOwners.find(unit->second);
      if (owner == reflectedMethodOwners.end() ||
          owner->second != dispatchAnalysis.lookup(method.getOwner()).getId())
        return std::nullopt;
      return unit->second;
    };
    for (sim::SimClassDeclOp declaration : dispatchAnalysis.getClasses()) {
      const uint64_t classID = declaration.getId();
      uint32_t flags = (declaration.getIsInterface() ? 1u : 0u) |
                       (declaration.getIsAbstract() ? 2u : 0u);
      classDispatchParentBindings.push_back({classID, 0, 0, flags});
      if (auto base = declaration.getBase())
        classDispatchParentBindings.push_back(
            {classID, dispatchAnalysis.lookup(*base).getId(), 1, 0});
      if (ArrayAttr interfaces = declaration.getInterfacesAttr())
        for (Attribute attribute : interfaces) {
          auto reference = cast<FlatSymbolRefAttr>(attribute);
          classDispatchParentBindings.push_back(
              {classID, dispatchAnalysis.lookup(reference.getValue()).getId(),
               2, 0});
        }
    }
    for (auto method :
         design.getBody().front().getOps<sim::SimClassMethodDeclOp>()) {
      if (!method.getIsVirtual())
        continue;
      uint32_t codeUnitIndex = UINT32_MAX;
      uint32_t flags =
          (method.getIsTask() ? 1u : 0u) | (method.getIsPure() ? 2u : 0u);
      if (auto index = reflectedCodeUnit(method))
        codeUnitIndex = *index;
      if (codeUnitIndex == UINT32_MAX)
        flags |= 4;
      classDispatchMethodBindings.push_back(
          {dispatchAnalysis.lookup(method.getOwner()).getId(),
           *method.getSlot(), *method.getSignatureId(), codeUnitIndex, flags});
    }
    for (auto dispatch : classCallDispatchDeclarations) {
      auto call = symbols.lookupNearestSymbolFrom<sim::SimVPICallDeclOp>(
          dispatch, dispatch.getCallAttr());
      auto method = symbols.lookupNearestSymbolFrom<sim::SimClassMethodDeclOp>(
          dispatch, dispatch.getMethodAttr());
      auto receiver = dispatchAnalysis.lookup(
          cast<sim::ClassHandleType>(dispatch.getReceiverType()));
      // A zero target is the contract header, including an empty pure domain.
      callDispatchBindings.push_back({call.getId(), 0, receiver.getId(),
                                      *method.getSlot(),
                                      *method.getSignatureId()});
      for (auto implementation : dispatchAnalysis.compatibleImplementations(
               receiver, *method.getSlot(), *method.getSignatureId(),
               method.getIsTask())) {
        auto index = reflectedCodeUnit(implementation);
        if (!index)
          continue;
        callDispatchBindings.push_back({call.getId(), objects[*index].id,
                                        receiver.getId(), *method.getSlot(),
                                        *method.getSignatureId()});
      }
    }
    llvm::sort(callDispatchBindings, [](const auto &left, const auto &right) {
      return std::tie(left.callID, left.codeUnitID) <
             std::tie(right.callID, right.codeUnitID);
    });
    llvm::sort(classDispatchMethodBindings,
               [](const auto &left, const auto &right) {
                 return std::tie(left.classID, left.slot, left.signatureID) <
                        std::tie(right.classID, right.slot, right.signatureID);
               });
    llvm::sort(
        classDispatchParentBindings, [](const auto &left, const auto &right) {
          return std::tie(left.classID, left.kind, left.parentClassID) <
                 std::tie(right.classID, right.kind, right.parentClassID);
        });
  }

  if (!interfaceCallDeclarations.empty()) {
    // Source-owned contracts have already proved the original callable ABI.
    // Retain nominal membership and declaration-owned extern implementation
    // identities so the reader can independently derive each call's targets.
    SymbolTableCollection symbols;
    DenseSet<Operation *> requiredMembers;
    for (auto contract : interfaceCallDeclarations)
      requiredMembers.insert(
          symbols.lookupNearestSymbolFrom<sim::SimVPIInterfaceMemberDeclOp>(
              contract, contract.getMemberAttr()));
    struct MemberRecord {
      sim::SimVPIInterfaceMemberDeclOp declaration;
      uint32_t nominal;
    };
    SmallVector<MemberRecord> members;
    DenseSet<uint32_t> nominalTypes;
    auto nominalReference = [&](Operation *source, FlatSymbolRefAttr reference,
                                uint32_t &packed) -> LogicalResult {
      auto type = symbols.lookupNearestSymbolFrom<sim::SimVPITypespecDeclOp>(
          source, reference);
      auto found = typespecRefs.find(type);
      if (found == typespecRefs.end() ||
          !tryPackTableIndex(found->second.table, found->second.index, packed))
        return source->emitOpError("interface nominal type was not serialized");
      return success();
    };
    for (auto member :
         design.getBody().front().getOps<sim::SimVPIInterfaceMemberDeclOp>()) {
      if (!requiredMembers.contains(member))
        continue;
      uint32_t nominal;
      if (failed(
              nominalReference(member, member.getInterfaceTypeAttr(), nominal)))
        return failure();
      members.push_back({member, nominal});
      nominalTypes.insert(nominal);
    }
    llvm::sort(members, [](auto left, auto right) {
      return std::make_pair(left.nominal, left.declaration.getName()) <
             std::make_pair(right.nominal, right.declaration.getName());
    });
    DenseMap<std::pair<Attribute, Attribute>, uint32_t> signatureIDs;
    auto internSignature = [&](TypeAttr type, DenseI32ArrayAttr directions) {
      auto [entry, inserted] = signatureIDs.try_emplace(
          std::make_pair(Attribute(type), Attribute(directions)),
          static_cast<uint32_t>(signatureIDs.size()) + 1);
      return entry->second;
    };
    DenseMap<Operation *, uint32_t> memberIndices;
    for (auto [index, record] : llvm::enumerate(members)) {
      auto member = record.declaration;
      memberIndices[member] = static_cast<uint32_t>(index);
      interfaceCallables.push_back(
          {record.nominal, member.getName(),
           static_cast<uint16_t>(member.getMemberKind() == sim::EntryKind::Task
                                     ? VPIObjectKind::Task
                                     : VPIObjectKind::Function),
           static_cast<uint16_t>(member.getIsExtern()),
           internSignature(member.getSignatureAttr(),
                           member.getDirectionsAttr())});
    }
    for (auto instance : design.getBody()
                             .front()
                             .getOps<sim::SimVPIInterfaceInstanceBindingOp>()) {
      uint32_t nominal;
      if (failed(nominalReference(instance, instance.getInterfaceTypeAttr(),
                                  nominal)))
        return failure();
      if (!nominalTypes.contains(nominal))
        continue;
      auto scope = scopeIndices.find(instance.getScopeId());
      if (scope == scopeIndices.end()) {
        instance.emitOpError("interface instance scope was not serialized");
        return failure();
      }
      interfaceInstances.push_back({scope->second, nominal});
    }
    DenseSet<uint32_t> requiredSignatureUnits;
    for (auto callable :
         design.getBody().front().getOps<sim::SimVPICallableDeclOp>()) {
      if (!callable.getInterfaceMemberAttr())
        continue;
      auto member =
          symbols.lookupNearestSymbolFrom<sim::SimVPIInterfaceMemberDeclOp>(
              callable, callable.getInterfaceMemberAttr());
      auto index = memberIndices.find(member);
      if (index == memberIndices.end())
        continue;
      auto declaration = codeUnitObjectIndices.find(callable.getCodeUnitId());
      // Ordinary extern calls execute the resolved provider directly. An extern
      // fork/join executes its declared aggregation unit, including zero
      // exports.
      uint64_t implementationID = callable.getCodeUnitId();
      if (auto exports = callable.getInterfaceExports();
          exports && !callable.getIsForkJoin())
        implementationID = exports->front();
      auto implementation = codeUnitObjectIndices.find(implementationID);
      if (declaration == codeUnitObjectIndices.end() ||
          implementation == codeUnitObjectIndices.end()) {
        callable.emitOpError("interface callable endpoint was not serialized");
        return failure();
      }
      uint32_t scope = scopeIndices.lookup(objects[declaration->second].scope);
      interfaceCallableBindings.push_back(
          {index->second, scope, declaration->second, implementation->second});
      interfaceDeclarationIDs.insert(callable.getCodeUnitId());
      requiredSignatureUnits.insert(declaration->second);
      requiredSignatureUnits.insert(implementation->second);
    }
    // Source ABI facts are emitted from declarations, independently of the
    // selected implementation rows. Omit facts with no dispatch endpoint.
    for (auto callable :
         design.getBody().front().getOps<sim::SimVPICallableDeclOp>()) {
      auto unit = codeUnitObjectIndices.find(callable.getCodeUnitId());
      if (unit == codeUnitObjectIndices.end() ||
          !requiredSignatureUnits.contains(unit->second))
        continue;
      callableSignatureBindings.push_back(
          {unit->second,
           internSignature(callable.getSignatureAttr(),
                           callable.getDirectionsAttr()),
           (callable.getInterfaceExportsAttr() ? 1u : 0u) |
               (callable.getIsForkJoin() ? 2u : 0u)});
    }
    llvm::sort(callableSignatureBindings,
               [](const auto &left, const auto &right) {
                 return left.unit < right.unit;
               });
    for (auto contract : interfaceCallDeclarations) {
      auto call = symbols.lookupNearestSymbolFrom<sim::SimVPICallDeclOp>(
          contract, contract.getCallAttr());
      auto member =
          symbols.lookupNearestSymbolFrom<sim::SimVPIInterfaceMemberDeclOp>(
              contract, contract.getMemberAttr());
      interfaceCallBindings.push_back(
          {call.getId(), memberIndices.lookup(member), contract.getAccess()});
    }
    llvm::sort(interfaceInstances, [](const auto &left, const auto &right) {
      return left.scope < right.scope;
    });
    llvm::sort(interfaceCallableBindings,
               [](const auto &left, const auto &right) {
                 return std::tie(left.member, left.scope) <
                        std::tie(right.member, right.scope);
               });
    llvm::sort(interfaceCallBindings, [](const auto &left, const auto &right) {
      return left.id < right.id;
    });
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::addStatementRelations() {
  for (sim::SimVPIStatementRelationDeclOp relation : relationDeclarations) {
    TableKind sourceTable = TableKind::Scope;
    uint32_t sourceIndex = 0;
    switch (relation.getSourceKind()) {
    case sim::VPIStatementSourceKind::Scope: {
      auto source = scopeIndices.find(relation.getSourceId());
      if (source == scopeIndices.end()) {
        relation.emitOpError("relation source scope was not serialized");
        return failure();
      }
      sourceIndex = source->second;
      break;
    }
    case sim::VPIStatementSourceKind::CodeUnit: {
      sourceTable = TableKind::Object;
      auto source = codeUnitObjectIndices.find(relation.getSourceId());
      if (source == codeUnitObjectIndices.end()) {
        relation.emitOpError("relation source code unit was not serialized");
        return failure();
      }
      sourceIndex = source->second;
      break;
    }
    case sim::VPIStatementSourceKind::Statement: {
      sourceTable = TableKind::Statement;
      auto source = statementIndices.find(relation.getSourceId());
      if (source == statementIndices.end()) {
        relation.emitOpError("relation source statement was not serialized");
        return failure();
      }
      sourceIndex = source->second;
      break;
    }
    case sim::VPIStatementSourceKind::Anchor: {
      auto source = anchorsByInventoryId.find(relation.getSourceId());
      if (source == anchorsByInventoryId.end()) {
        relation.emitOpError("relation source VPI anchor was not serialized");
        return failure();
      }
      auto reference = anchorRefs.find(source->second);
      if (reference == anchorRefs.end()) {
        relation.emitOpError(
            "relation source VPI anchor has no image object reference");
        return failure();
      }
      sourceTable = reference->second.table;
      sourceIndex = reference->second.index;
      break;
    }
    }
    auto target = statementIndices.find(relation.getTargetStatementId());
    if (target == statementIndices.end()) {
      relation.emitOpError("relation target statement was not serialized");
      return failure();
    }
    uint32_t targetIndexAndTable = 0;
    if (!tryPackTableIndex(TableKind::Statement, target->second,
                           targetIndexAndTable)) {
      relation.emitOpError("relation target table index cannot be packed");
      return failure();
    }
    for (uint32_t mode = 0; mode != 2; ++mode) {
      if ((relation.getModeMask() & (uint32_t{1} << mode)) == 0)
        continue;
      bool iterate = mode != 0;
      uint16_t sourceKindAndTable = 0;
      if (!tryPackRelationSource(sourceTable, relation.getSourceVpiKind(),
                                 iterate, sourceKindAndTable)) {
        relation.emitOpError("relation source VPI kind cannot be packed");
        return failure();
      }
      if (relations.size() == UINT32_MAX) {
        relation.emitOpError(
            "reflection relation table exceeds 32-bit indices");
        return failure();
      }
      relations.push_back(
          {sourceTable, sourceIndex, iterate, targetIndexAndTable,
           static_cast<uint32_t>(relation.getOrdinal()),
           static_cast<uint16_t>(relation.getSelector()), sourceKindAndTable});
    }
  }
  DenseMap<uint64_t, ImageObjectRef> initializerScopes;
  if (includeStatements) {
    DenseMap<uint32_t, ImageObjectRef> sourceScopes;
    auto recordSourceScope = [&](uint32_t source, TableKind table,
                                 uint32_t index) {
      uint32_t kind =
          table == TableKind::Scope ? sim::vpiKindForScope(scopes[index])
          : table == TableKind::Statement
              ? statements[index].declaration.getVpiKind()
          : table == TableKind::StaticObject ? staticObjects[index].vpiKind
                                             : objects[index].vpiKind;
      sourceScopes.try_emplace(source, ImageObjectRef{table, index, kind});
    };
    for (const RelationRecord &relation : relations) {
      if (!relation.iterate &&
          relation.selector ==
              static_cast<uint32_t>(VPIRelationKind::ScopeRel)) {
        uint32_t source = 0;
        if (!tryPackTableIndex(relation.sourceTable, relation.sourceIndex,
                               source))
          return failure();
        recordSourceScope(source,
                          unpackTableIndexKind(relation.targetIndexAndTable),
                          unpackTableIndex(relation.targetIndexAndTable));
        continue;
      }
      // IEEE 1800-2023 37.12, 37.27: a named event array has no vpiScope
      // relation of its own; its declaring scope owns it via
      // vpiNamedEventArray.
      if (relation.iterate &&
          relation.selector ==
              static_cast<uint32_t>(VPIObjectKind::NamedEventArray)) {
        const auto *owner = findVPIObjectKind(
            unpackRelationSourceKind(relation.sourceKindAndTable));
        if (owner && (owner->families & vpiFamilyMask(VPIObjectFamily::Scope)))
          recordSourceScope(relation.targetIndexAndTable, relation.sourceTable,
                            relation.sourceIndex);
      }
    }
    DenseMap<uint64_t, ImageObjectRef> initializerSources = storageRefs;
    for (sim::SimVPIClassMemberDeclOp member : classMembers)
      if (auto storage = member.getStaticStorage();
          storage && typespecsBySymbol.contains(member.getOwner()))
        initializerSources[*storage] = classMemberRefs.lookup(member);
    for (auto [storage, anchor] : eventArrayStorage)
      initializerSources[cast<sim::SimStorageDeclOp>(storage).getId()] =
          anchorRefs.lookup(anchor);
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIInitializerBindingOp>()) {
      auto source = initializerSources.find(binding.getStorageId());
      uint32_t packed = 0;
      if (source == initializerSources.end() ||
          !tryPackTableIndex(source->second.table, source->second.index,
                             packed) ||
          !sourceScopes.contains(packed)) {
        binding.emitOpError(
            "initializer source variable or lexical scope was not serialized");
        return failure();
      }
      initializerBindings.push_back({binding.getCodeUnitId(), packed, 0});
      initializerScopes.try_emplace(binding.getCodeUnitId(),
                                    sourceScopes.lookup(packed));
    }
    llvm::sort(initializerBindings, [](auto left, auto right) {
      return left.codeUnitID < right.codeUnitID;
    });
  }

  for (auto [ordinal, call] : llvm::enumerate(callDeclarations)) {
    const auto binding = callSiteBindings[ordinal];
    TableKind sourceTable = unpackTableIndexKind(binding.object);
    uint32_t sourceIndex = unpackTableIndex(binding.object);
    const uint32_t callKind = call.getVpiKind();
    // The nearest retained scope owns the occurrence; enclosing expressions
    // and composite statements do not become false lexical scopes. A call in
    // a statement has that statement's lexical owner, which is the gen scope
    // of a generated process (IEEE 1800-2023 37.85). A call statement is its
    // own statement record, so the two vpiScope relations must agree.
    TableKind scopeTable = TableKind::Scope;
    uint32_t scopeIndex = scopeIndices.lookup(call.getScopeId());
    uint32_t scopeKind = sim::vpiKindForScope(scopes[scopeIndex]);
    if (auto enclosing = call.getEnclosingStatementId()) {
      uint32_t index = statementIndices.lookup(*enclosing);
      auto statement = statements[index].declaration;
      ImageObjectRef owner = statement.getIsScope()
                                 ? ImageObjectRef{TableKind::Statement, index,
                                                  statement.getVpiKind()}
                                 : statementScopeRefs[index];
      scopeTable = owner.table;
      scopeIndex = owner.index;
      scopeKind = owner.vpiKind;
    } else {
      auto source = codeUnitSourceRefs.find(call.getCodeUnitId());
      ImageObjectRef ownerRef =
          source != codeUnitSourceRefs.end()
              ? source->second
              : ImageObjectRef{TableKind::Object, binding.owner,
                               objects[binding.owner].vpiKind};
      const auto *owner = findVPIObjectKind(ownerRef.vpiKind);
      if (owner && (owner->families & vpiFamilyMask(VPIObjectFamily::Scope))) {
        scopeTable = ownerRef.table;
        scopeIndex = ownerRef.index;
        scopeKind = ownerRef.vpiKind;
      }
    }
    if (auto initializer = initializerScopes.find(call.getCodeUnitId());
        initializer != initializerScopes.end()) {
      scopeTable = initializer->second.table;
      scopeIndex = initializer->second.index;
      scopeKind = initializer->second.vpiKind;
    }
    if (findVPITraversal(callKind,
                         static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                         VPITraversalMode::Handle) &&
        failed(addRelation(call, sourceTable, sourceIndex, callKind,
                           static_cast<uint32_t>(VPIRelationKind::ScopeRel),
                           VPITraversalMode::Handle, scopeTable, scopeIndex,
                           scopeKind)))
      return failure();
    if (auto calleeID = call.getCalleeCodeUnitId()) {
      uint32_t callee = codeUnitObjectIndices.lookup(*calleeID);
      auto mapped = codeUnitSourceRefs.find(*calleeID);
      ImageObjectRef target = mapped != codeUnitSourceRefs.end()
                                  ? mapped->second
                                  : ImageObjectRef{TableKind::Object, callee,
                                                   objects[callee].vpiKind};
      if (failed(addRelation(call, sourceTable, sourceIndex, callKind,
                             target.vpiKind, VPITraversalMode::Handle,
                             target.table, target.index, target.vpiKind)))
        return failure();
    }
  }

  for (auto declaration : foreachDeclarations) {
    uint32_t statement = statementIndices.lookup(declaration.getStatementId());
    uint32_t foreachKind = static_cast<uint32_t>(VPIObjectKind::ForeachStmt);
    ImageObjectRef collection;
    if (declaration.getCollection().getKind() ==
        sim::VPIObjectRefKind::Storage) {
      auto found = storageRefs.find(
          declaration.getCollection().getId().getValue().getZExtValue());
      if (found == storageRefs.end()) {
        declaration.emitOpError("foreach collection was not serialized");
        return failure();
      }
      collection = found->second;
    } else {
      auto local = localsBySymbol.lookup(
          declaration.getCollection().getSymbol().getValue());
      if (!local || !objectIndices.contains(local)) {
        declaration.emitOpError("foreach local collection was not serialized");
        return failure();
      }
      collection = {TableKind::Object, objectIndices.lookup(local),
                    sim::vpiKindForClassMember(local.getVpiType())};
    }
    if (failed(addRelation(declaration, TableKind::Statement, statement,
                           foreachKind,
                           static_cast<uint32_t>(VPIRelationKind::VariablesRel),
                           VPITraversalMode::Iterate, collection.table,
                           collection.index, collection.vpiKind, 0)))
      return failure();
    for (auto [ordinal, index] :
         llvm::enumerate(declaration.getLoopVariables())) {
      ImageObjectRef target;
      if (auto symbol = dyn_cast<FlatSymbolRefAttr>(index)) {
        auto local = localsBySymbol.lookup(symbol.getValue());
        target = {TableKind::Object, objectIndices.lookup(local),
                  sim::vpiKindForClassMember(local.getVpiType())};
      } else {
        target = {TableKind::StaticObject,
                  foreachNullIndices.lookup(
                      foreachNullIDs.lookup({declaration, ordinal})),
                  static_cast<uint32_t>(VPIObjectKind::Operation)};
      }
      if (failed(addRelation(
              declaration, TableKind::Statement, statement, foreachKind,
              static_cast<uint32_t>(VPIRelationKind::LoopVarsRel),
              VPITraversalMode::Iterate, target.table, target.index,
              target.vpiKind, ordinal)))
        return failure();
    }
  }
  return success();
}

std::optional<DesignDatabaseSerializer::ImageObjectRef>
DesignDatabaseSerializer::resolvePhysicalReference(
    Operation *use, sim::VPIObjectRefAttr reference, StringRef endpoint) {
  uint64_t id =
      reference.getId() ? reference.getId().getValue().getZExtValue() : 0;
  std::optional<ImageObjectRef> resolved;
  switch (reference.getKind()) {
  case sim::VPIObjectRefKind::Statement: {
    auto found = statementIndices.find(id);
    if (found != statementIndices.end())
      resolved = ImageObjectRef{TableKind::Statement, found->second,
                                statementKinds.lookup(id)};
    break;
  }
  case sim::VPIObjectRefKind::CodeUnit: {
    auto found = codeUnitObjectIndices.find(id);
    if (found != codeUnitObjectIndices.end() && objects[found->second].vpiKind)
      resolved = ImageObjectRef{TableKind::Object, found->second,
                                objects[found->second].vpiKind};
    break;
  }
  case sim::VPIObjectRefKind::Storage: {
    auto found = storageRefs.find(id);
    if (found != storageRefs.end())
      resolved = found->second;
    break;
  }
  case sim::VPIObjectRefKind::Net: {
    auto found = netRefs.find(id);
    if (found != netRefs.end())
      resolved = found->second;
    break;
  }
  case sim::VPIObjectRefKind::NetIdentity: {
    auto found = netIdentityRefs.find(id);
    if (found != netIdentityRefs.end())
      resolved = found->second;
    break;
  }
  case sim::VPIObjectRefKind::EnumConstant: {
    auto found = enumConstantsById.find(id);
    if (found != enumConstantsById.end())
      resolved =
          ImageObjectRef{TableKind::Object, objectIndices.lookup(found->second),
                         uint32_t(VPIObjectKind::EnumConst)};
    break;
  }
  case sim::VPIObjectRefKind::Port: {
    auto found = portRefs.find(id);
    if (found != portRefs.end())
      resolved = found->second;
    break;
  }
  case sim::VPIObjectRefKind::DefinitionMember:
    break;
  case sim::VPIObjectRefKind::Symbol: {
    StringRef name = reference.getSymbol().getValue();
    if (auto anchor = anchorsBySymbol.find(name);
        anchor != anchorsBySymbol.end())
      resolved = anchorRefs.lookup(anchor->second);
    else if (auto typespec = typespecsBySymbol.find(name);
             typespec != typespecsBySymbol.end())
      resolved = typespecRefs.lookup(typespec->second);
    else if (auto source = sourceInheritanceBySymbol.find(name);
             source != sourceInheritanceBySymbol.end())
      resolved = sourceInheritanceRefs.lookup(source->second);
    else if (auto alias = unresolvedAliasesBySymbol.find(name);
             alias != unresolvedAliasesBySymbol.end())
      resolved = unresolvedAliasRefs.lookup(alias->second);
    else if (auto nettype = nettypesBySymbol.find(name);
             nettype != nettypesBySymbol.end())
      resolved = nettypeRefs.lookup(nettype->second);
    else if (auto member = classMembersBySymbol.find(name);
             member != classMembersBySymbol.end())
      resolved = classMemberRefs.lookup(member->second);
    else if (auto call = callRefsBySymbol.find(name);
             call != callRefsBySymbol.end())
      resolved = call->second.getStatementId()
                     ? ImageObjectRef{TableKind::Statement,
                                      statementIndices.lookup(
                                          *call->second.getStatementId()),
                                      call->second.getVpiKind()}
                     : ImageObjectRef{TableKind::Object,
                                      objectIndices.lookup(call->second),
                                      call->second.getVpiKind()};
    else if (auto local = localsBySymbol.find(name);
             local != localsBySymbol.end())
      resolved = ImageObjectRef{
          TableKind::Object, objectIndices.lookup(local->second),
          sim::vpiKindForClassMember(local->second.getVpiType())};
    break;
  }
  }
  if (!resolved)
    use->emitOpError() << endpoint << " VPI reference " << reference
                       << " was not serialized";
  return resolved;
}

sim::SimVPIExpressionDeclOp
DesignDatabaseSerializer::expressionFor(sim::VPIObjectRefAttr reference) {
  return reference.getKind() == sim::VPIObjectRefKind::Symbol
             ? expressionsBySymbol.lookup(reference.getSymbol().getValue())
             : sim::SimVPIExpressionDeclOp{};
}

sim::SimVPIDefinitionMemberDeclOp
DesignDatabaseSerializer::definitionMemberFor(sim::VPIObjectRefAttr reference) {
  return reference.getKind() == sim::VPIObjectRefKind::Symbol
             ? definitionMembersBySymbol.lookup(
                   reference.getSymbol().getValue())
             : sim::SimVPIDefinitionMemberDeclOp{};
}

LogicalResult DesignDatabaseSerializer::resolveGeneralRelations() {
  // Explicit graph edges cannot replace or extend a slice owned by another
  // inventory producer. In particular, typespec owners, aliases, and lexical
  // anchors synthesize relations that are not all tagged automatic in the LRM
  // traversal model. Check the final physical identities, including backings.
  DenseSet<uint64_t> synthesizedRelationGroups;
  for (const RelationRecord &relation : relations)
    synthesizedRelationGroups.insert(
        relationIdentity(relation.sourceIndex, relation.selector,
                         relation.sourceKindAndTable, 0)
            .first);
  auto isCaseLabel = [&](sim::SimVPIRelationDeclOp relation) {
    auto source = relation.getSource();
    if (source.getKind() != sim::VPIObjectRefKind::Statement ||
        relation.getSelector() != uint32_t(VPIRelationKind::ExprRel) ||
        relation.getMode() != sim::VPIRelationMode::Iterate)
      return false;
    auto statement =
        statementIndices.find(source.getId().getValue().getZExtValue());
    return statement != statementIndices.end() &&
           statements[statement->second].declaration.getVpiKind() ==
               uint32_t(VPIObjectKind::CaseItem);
  };
  auto isOrderedArgument = [&](sim::SimVPIRelationDeclOp relation) {
    if (relation.getMode() != sim::VPIRelationMode::Iterate)
      return false;
    auto source = relation.getSource();
    if (source.getKind() != sim::VPIObjectRefKind::Symbol)
      return false;
    StringRef name = source.getSymbol().getValue();
    auto anchor = anchorsBySymbol.lookup(name);
    if (anchor && anchor.getVpiKind() == uint32_t(VPIObjectKind::Tchk))
      return relation.getSelector() == uint32_t(VPIRelationKind::ExprRel);
    if (relation.getSelector() != uint32_t(VPIRelationKind::ArgumentRel))
      return false;
    if (anchor)
      return anchor.getVpiKind() == uint32_t(VPIObjectKind::PropertyInst);
    auto found = callRefsBySymbol.find(name);
    return found != callRefsBySymbol.end() &&
           (found->second.getVpiKind() == uint32_t(VPIObjectKind::FuncCall) ||
            found->second.getVpiKind() == uint32_t(VPIObjectKind::TaskCall) ||
            found->second.getUserTaskSlotAttr());
  };
  auto expressionUseSource = [&](sim::SimVPIRelationDeclOp relation) {
    if (!isCaseLabel(relation))
      return relation.getSource();
    auto index = statementIndices.lookup(
        relation.getSource().getId().getValue().getZExtValue());
    auto parent = statements[index].declaration.getParentIdAttr();
    return parent ? sim::VPIObjectRefAttr::get(relation.getContext(),
                                               sim::VPIObjectRefKind::Statement,
                                               parent)
                  : sim::VPIObjectRefAttr{};
  };
  DenseSet<Attribute> compactExpressionGroups;
  DenseSet<std::pair<Attribute, Attribute>> caseTargets;
  for (auto relation : generalRelationDeclarations)
    if ((isCaseLabel(relation) || isOrderedArgument(relation)) &&
        (!caseTargets.insert({relation.getSource(), relation.getTarget()})
              .second ||
         expressionFor(relation.getTarget()) ||
         relation.getTarget().getKind() ==
             sim::VPIObjectRefKind::DefinitionMember))
      compactExpressionGroups.insert(relation.getSource());
  // The uses of a definition member that an expression root records, as pairs
  // of the using object and the member.
  DenseSet<std::pair<Attribute, Attribute>> exactUses;
  for (auto forward : generalRelationDeclarations)
    if (forward.getTarget().getKind() ==
            sim::VPIObjectRefKind::DefinitionMember &&
        (forward.getMode() == sim::VPIRelationMode::Handle ||
         isCaseLabel(forward) || isOrderedArgument(forward)))
      exactUses.insert({expressionUseSource(forward), forward.getTarget()});
  for (sim::SimVPIRelationDeclOp relation : generalRelationDeclarations) {
    if (serializedNetInventory.contains(relation))
      continue;
    if (relation.getSource().getKind() ==
        sim::VPIObjectRefKind::DefinitionMember) {
      // Whole contextual declaration Uses are derived from the independently
      // validated forward root. They need no per-instance reverse record.
      bool exactUse =
          relation.getSelector() == uint32_t(VPIRelationKind::UseRel) &&
          relation.getMode() == sim::VPIRelationMode::Iterate &&
          exactUses.contains({relation.getTarget(), relation.getSource()});
      if (!exactUse) {
        relation.emitOpError("contextual declaration relation requires an "
                             "exact expression root");
        return failure();
      }
      continue;
    }
    if (definitionMemberFor(relation.getSource())) {
      expressionRootDeclarations.push_back(relation);
      continue;
    }
    if (auto expression = expressionFor(relation.getSource())) {
      if (relation.getSelector() == uint32_t(VPIObjectKind::Attribute)) {
        auto target = resolvePhysicalReference(relation, relation.getTarget(),
                                               "expression attribute");
        if (!target || target->table != TableKind::StaticObject ||
            target->vpiKind != uint32_t(VPIObjectKind::Attribute))
          return failure();
        expressionAttributeGroups[expression].emplace_back(
            relation.getOrdinal(), target->index);
      } else if (reflection::isVPIComputedChildRelation(expression.getVpiKind(),
                                                        relation.getSelector()))
        expressionChildren[expression].push_back(relation);
      continue;
    }
    if (relation.getSelector() == uint32_t(VPIRelationKind::ParentRel) &&
        expressionFor(relation.getTarget()) &&
        relation.getSource().getKind() == sim::VPIObjectRefKind::Symbol) {
      auto source =
          anchorsBySymbol.lookup(relation.getSource().getSymbol().getValue());
      if (source && source.getVpiKind() == uint32_t(VPIObjectKind::Attribute))
        continue; // The expression attribute table supplies the inverse.
    }
    auto formal =
        relation.getTarget().getKind() == sim::VPIObjectRefKind::Symbol
            ? anchorsBySymbol.lookup(
                  relation.getTarget().getSymbol().getValue())
            : sim::SimVPIObjectAnchorOp{};
    bool bareFormal = formal && isVPIAssertionFormal(formal.getVpiKind()) &&
                      relation.getMode() == sim::VPIRelationMode::Handle;
    if (bareFormal ||
        ((isCaseLabel(relation) || isOrderedArgument(relation)) &&
         compactExpressionGroups.contains(relation.getSource())) ||
        expressionFor(relation.getTarget()) ||
        relation.getTarget().getKind() ==
            sim::VPIObjectRefKind::DefinitionMember) {
      expressionRootDeclarations.push_back(relation);
      continue;
    }
    std::optional<ImageObjectRef> source =
        resolvePhysicalReference(relation, relation.getSource(), "source");
    std::optional<ImageObjectRef> target =
        resolvePhysicalReference(relation, relation.getTarget(), "target");
    if (!source || !target)
      return failure();
    auto mode = static_cast<VPITraversalMode>(
        static_cast<uint32_t>(relation.getMode()));
    uint16_t packedSource = 0;
    if (!tryPackRelationSource(source->table, source->vpiKind,
                               mode == VPITraversalMode::Iterate,
                               packedSource)) {
      relation.emitOpError("relation source VPI kind cannot be packed");
      return failure();
    }
    if (synthesizedRelationGroups.contains(
            relationIdentity(source->index, relation.getSelector(),
                             packedSource, 0)
                .first)) {
      relation.emitOpError(
          "relation source, selector, and access mode are already supplied "
          "by design inventory");
      return failure();
    }
    if (failed(addRelation(relation, source->table, source->index,
                           source->vpiKind, relation.getSelector(), mode,
                           target->table, target->index, target->vpiKind,
                           static_cast<uint32_t>(relation.getOrdinal()))))
      return failure();
  }
  if (relations.size() > UINT32_MAX) {
    design.emitOpError("reflection relation table exceeds 32-bit indices");
    return failure();
  }
  llvm::sort(relations, [](const RelationRecord &left,
                           const RelationRecord &right) {
    return std::tie(left.sourceTable, left.sourceIndex, left.selector,
                    left.iterate, left.ordinal, left.targetIndexAndTable) <
           std::tie(right.sourceTable, right.sourceIndex, right.selector,
                    right.iterate, right.ordinal, right.targetIndexAndTable);
  });
  // An item of an unnamed block is reached through its block, never by name.
  // The validator applies the same rule to the same vpiScope relations.
  for (const RelationRecord &relation : relations) {
    TableKind scopeTable = unpackTableIndexKind(relation.targetIndexAndTable);
    uint32_t scopeIndex = unpackTableIndex(relation.targetIndexAndTable);
    if (relation.sourceTable == TableKind::Object && !relation.iterate &&
        relation.selector == uint16_t(VPIRelationKind::ScopeRel) &&
        scopeTable == TableKind::Statement &&
        isUnnamedBlockItemScope(
            scopeTable, statements[scopeIndex].declaration.getVpiKind()))
      objects[relation.sourceIndex].indexName = false;
  }

  for (sim::SimVPIObjectAnchorOp anchor : anchors) {
    DenseI64ArrayAttr ranges = anchor.getIndexRangesAttr();
    DenseI64ArrayAttr sparse = anchor.getSparseIndicesAttr();
    if (!ranges && !sparse)
      continue;
    auto object = objectIndices.find(anchor);
    if (object == objectIndices.end()) {
      anchor.emitOpError("relation-indexed VPI array was not serialized");
      return failure();
    }
    const auto *access = findVPIIndexedAccess(anchor.getVpiKind());
    if (!access ||
        access->accessKind != VPIIndexedAccessKind::RelationElement) {
      anchor.emitOpError(
          "relation-indexed VPI array has no generated access policy");
      return failure();
    }
    RelationIndexRecord record;
    record.objectIndex = object->second;
    uint64_t expectedElements = 0;
    if (ranges) {
      ArrayRef<int64_t> values = ranges.asArrayRef();
      if (values.empty() || values.size() % 2 != 0 ||
          values.size() / 2 > UINT16_MAX ||
          relationIndexDimensions.size() > UINT32_MAX) {
        anchor.emitOpError("fixed VPI array dimensions cannot be encoded");
        return failure();
      }
      record.firstDimension =
          static_cast<uint32_t>(relationIndexDimensions.size());
      record.dimensionCount = static_cast<uint16_t>(values.size() / 2);
      expectedElements = 1;
      for (size_t offset = 0; offset != values.size(); offset += 2) {
        uint64_t ordinal = 0, extent = 0;
        if (!declaredIndexOrdinal(values[offset], values[offset + 1],
                                  values[offset], ordinal, extent) ||
            extent > UINT32_MAX || expectedElements > UINT32_MAX / extent) {
          anchor.emitOpError("fixed VPI array extent exceeds relation image");
          return failure();
        }
        relationIndexDimensions.push_back({values[offset], values[offset + 1]});
        expectedElements *= extent;
      }
    } else {
      ArrayRef<int64_t> values = sparse.asArrayRef();
      if (values.size() > UINT32_MAX ||
          relationIndexKeys.size() > UINT32_MAX - values.size() ||
          relationIndexKeys.size() + values.size() >
              UINT32_MAX - values.size()) {
        anchor.emitOpError("sparse VPI array indices cannot be encoded");
        return failure();
      }
      expectedElements = values.size();
      record.dimensionCount = 1;
      record.flags = 1;
      record.firstOrdinalKey = static_cast<uint32_t>(relationIndexKeys.size());
      for (auto [ordinal, index] : llvm::enumerate(values))
        relationIndexKeys.push_back({index, static_cast<uint32_t>(ordinal)});
      record.firstKey = static_cast<uint32_t>(relationIndexKeys.size());
      for (auto [ordinal, index] : llvm::enumerate(values))
        relationIndexKeys.push_back({index, static_cast<uint32_t>(ordinal)});
      llvm::MutableArrayRef<RelationIndexKeyRecord> keys =
          llvm::MutableArrayRef(relationIndexKeys)
              .slice(record.firstKey, values.size());
      llvm::sort(keys, [](const RelationIndexKeyRecord &left,
                          const RelationIndexKeyRecord &right) {
        return left.index < right.index;
      });
      for (size_t index = 1; index < keys.size(); ++index)
        if (keys[index - 1].index == keys[index].index) {
          anchor.emitOpError("sparse VPI array contains a duplicate index");
          return failure();
        }
    }

    auto firstRelation = std::lower_bound(
        relations.begin(), relations.end(), record.objectIndex,
        [&](const RelationRecord &relation, uint32_t objectIndex) {
          return std::tie(relation.sourceTable, relation.sourceIndex,
                          relation.selector, relation.iterate) <
                 std::tuple(TableKind::Object, objectIndex,
                            static_cast<uint16_t>(access->relationSelector),
                            true);
        });
    uint32_t relationCount = 0;
    for (auto relation = firstRelation;
         relation != relations.end() &&
         relation->sourceTable == TableKind::Object &&
         relation->sourceIndex == record.objectIndex && relation->iterate &&
         relation->selector == access->relationSelector;
         ++relation) {
      if (relation->ordinal != relationCount) {
        anchor.emitOpError(
            "VPI array relations are not dense in declared index order");
        return failure();
      }
      ++relationCount;
    }
    if (relationCount != expectedElements) {
      anchor.emitOpError("VPI array relation count does not match its shape");
      return failure();
    }
    relationIndices.push_back(record);
  }
  llvm::sort(relationIndices, [](const RelationIndexRecord &left,
                                 const RelationIndexRecord &right) {
    return left.objectIndex < right.objectIndex;
  });
  for (size_t index = 1; index < relationIndices.size(); ++index)
    if (relationIndices[index - 1].objectIndex ==
        relationIndices[index].objectIndex) {
      design.emitOpError("duplicate relation index for a VPI array object");
      return failure();
    }
  for (auto [relationIndex, entry] : llvm::enumerate(relationIndices)) {
    uint32_t sourceKind = objects[entry.objectIndex].vpiKind;
    const auto *access = findVPIIndexedAccess(sourceKind);
    auto firstRelation = std::lower_bound(
        relations.begin(), relations.end(), entry.objectIndex,
        [&](const RelationRecord &relation, uint32_t objectIndex) {
          return std::tie(relation.sourceTable, relation.sourceIndex,
                          relation.selector, relation.iterate) <
                 std::tuple(TableKind::Object, objectIndex,
                            static_cast<uint16_t>(access->relationSelector),
                            true);
        });
    for (auto relation = firstRelation;
         relation != relations.end() &&
         relation->sourceTable == TableKind::Object &&
         relation->sourceIndex == entry.objectIndex && relation->iterate &&
         relation->selector == access->relationSelector;
         ++relation)
      relationIndexMembers.push_back({relation->targetIndexAndTable,
                                      static_cast<uint32_t>(relationIndex),
                                      relation->ordinal});
  }
  llvm::sort(relationIndexMembers, [](const RelationIndexMemberRecord &left,
                                      const RelationIndexMemberRecord &right) {
    return left.targetIndexAndTable < right.targetIndexAndTable;
  });
  for (size_t index = 1; index < relationIndexMembers.size(); ++index)
    if (relationIndexMembers[index - 1].targetIndexAndTable ==
        relationIndexMembers[index].targetIndexAndTable) {
      design.emitOpError("VPI object belongs to multiple static arrays");
      return failure();
    }
  return success();
}

} // namespace talos::bytecode
