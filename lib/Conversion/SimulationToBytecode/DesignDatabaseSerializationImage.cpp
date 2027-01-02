//===- DesignDatabaseSerializationImage.cpp - Image layout, writing -------===//
//
// Interning the strings, laying out the image's tables, and writing the
// tables, the name index and the header.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "BytecodeSerialization.h"

#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <cstddef>
#include <string>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

uint64_t DesignDatabaseSerializer::intern(StringRef value) {
  auto found = stringOffsets.find(value);
  if (found != stringOffsets.end())
    return found->second;
  uint64_t offset = strings.size();
  llvm::append_range(strings, value.bytes());
  strings.push_back(0);
  stringOffsets[value] = offset;
  return offset;
}

LogicalResult DesignDatabaseSerializer::planImageLayout() {
  strings = SmallVector<uint8_t>(1, 0);
  for (const auto &value : frozenValues)
    if (value.literalSpelling)
      intern(value.literalSpelling.getValue());
  for (auto scope : scopes) {
    intern(scope.getHierarchicalName().value_or(
        scope.getDebugName().value_or(fallbackName("scope", scope.getId()))));
    Source source = sourceFor(scope);
    if (!source.file.empty())
      intern(source.file);
  }
  for (const Record &object : objects) {
    intern(object.name);
    if (!object.source.file.empty())
      intern(object.source.file);
  }
  for (const StaticObjectRecord &object : staticObjects) {
    if (!object.name.empty())
      intern(object.name);
    if (!object.source.file.empty())
      intern(object.source.file);
  }
  for (StatementRecord statement : statements) {
    if (!statement.source.file.empty())
      intern(statement.source.file);
    if (auto name = statement.declaration.getName())
      intern(*name);
  }
  for (const TypeRecord &type : types)
    intern(type.name);
  for (const SemanticTypeRecord &type : semanticTypes) {
    if (StringAttr name = type.semantic.getName())
      intern(name.getValue());
    if (StringAttr modport = type.semantic.getModport())
      intern(modport.getValue());
  }
  for (const SemanticTypeEdgeRecord &edge : semanticTypeEdges)
    if (!edge.name.empty())
      intern(edge.name);
  for (const ClassMemberBindingRecord &member : classMemberBindings)
    intern(member.name);
  for (const ModportBindingRecord &modport : modportBindings)
    intern(modport.name);
  for (const InterfaceCallableRecord &member : interfaceCallables)
    intern(member.name);
  for (DefinitionRecord &definition : definitions) {
    intern(definition.declaration.getDefinitionName());
    if (!definition.source.file.empty())
      intern(definition.source.file);
  }
  for (DefinitionMemberRecord &member : definitionMembers) {
    if (!member.declaration.getMemberName().empty())
      intern(member.declaration.getMemberName());
    if (!member.source.file.empty())
      intern(member.source.file);
  }
  for (const FixedPropertyRecord &property : fixedProperties)
    if (property.kindAndFlags ==
        static_cast<uint16_t>(VPIPropertyValueKind::String))
      intern(property.stringPayload);
  for (const auto &node : expressionNodes)
    if (node.clockingName)
      intern(node.clockingName.getValue());
  if ((!semanticTypes.empty() || !staticObjects.empty() ||
       !definitions.empty()) &&
      strings.size() > UINT32_MAX) {
    design.emitOpError(
        "semantic reflection string table exceeds 32-bit offsets");
    return failure();
  }

  output = SmallVector<uint8_t>(HeaderLayout.size, 0);
  for (const auto &shape : expressionLeafShapes)
    if (shape.identifier)
      intern(shape.identifier.getValue());
  for (const auto &node : expressionNodes)
    if (!node.source.file.empty())
      intern(node.source.file);
  for (const auto &root : expressionRoots)
    if (!root.source.file.empty())
      intern(root.source.file);
  scopeOffset = output.size();
  for (auto [index, scope] : llvm::enumerate(scopes))
    scopeOffsets[scope.getId()] = scopeOffset + index * ScopeLayout.size;
  objectOffset = scopeOffset + scopes.size() * ScopeLayout.size;
  typeOffset = objectOffset + objects.size() * ObjectLayout.size;
  statementOffset = typeOffset + types.size() * TypeLayout.size;
  statementSiteOffset =
      statementOffset + statements.size() * StatementLayout.size;
  relationOffset =
      statementSiteOffset + statementSites.size() * StatementSiteLayout.size;
  // Without VPI, the directory exists only to carry waveform event bindings.
  hasSemanticDirectory = includeStatements || !eventBindings.empty();
  semanticDirectoryOffset =
      hasSemanticDirectory
          ? relationOffset + relations.size() * RelationLayout.size
          : 0;
  if (semanticDirectoryOffset > UINT32_MAX) {
    design.emitOpError("reflection extension directory exceeds 32-bit offset");
    return failure();
  }
  if (includeStatements)
    for (auto [index, scope] : llvm::enumerate(scopes))
      if (auto id = scope.getCoverageId();
          id && vpiObjectSetContains(VPIObjectSetID::DefinitionInstanceObjects,
                                     sim::vpiKindForScope(scope)))
        coverageScopeBindings.emplace_back(index, *id);
  coverageScopeDirectoryOffset =
      relationOffset + relations.size() * RelationLayout.size +
      (hasSemanticDirectory ? SemanticDirectoryLayout.size : 0) +
      (expressionAttributeRecords.empty()
           ? 0
           : ExpressionAttributeDirectoryLayout.size);
  semanticTypeOffset =
      coverageScopeDirectoryOffset +
      (coverageScopeBindings.empty() ? 0
                                     : CoverageScopeDirectoryLayout.size +
                                           coverageScopeBindings.size() *
                                               CoverageScopeBindingLayout.size);
  semanticTypeEdgeOffset =
      semanticTypeOffset + semanticTypes.size() * SemanticTypeLayout.size;
  semanticRootBindingOffset =
      semanticTypeEdgeOffset +
      semanticTypeEdges.size() * SemanticTypeEdgeLayout.size;
  classTypeBindingOffset =
      semanticRootBindingOffset +
      semanticRootBindings.size() * SemanticRootBindingLayout.size;
  semanticClassBindingOffset =
      classTypeBindingOffset +
      classTypeBindings.size() * ClassTypeBindingLayout.size;
  classMemberBindingOffset =
      semanticClassBindingOffset +
      semanticClassBindings.size() * SemanticClassBindingLayout.size;
  modportBindingOffset =
      classMemberBindingOffset +
      classMemberBindings.size() * ClassMemberBindingLayout.size;
  boxTypeBindingOffset =
      modportBindingOffset + modportBindings.size() * ModportBindingLayout.size;
  valueElementBindingOffset =
      boxTypeBindingOffset + boxTypeBindings.size() * BoxTypeBindingLayout.size;
  eventBindingOffset =
      valueElementBindingOffset +
      valueElementBindings.size() * ValueElementBindingLayout.size;
  eventArrayStorageBindingOffset =
      eventBindingOffset + eventBindings.size() * EventBindingLayout.size;
  threadOriginBindingOffset =
      eventArrayStorageBindingOffset +
      eventArrayStorageBindings.size() * EventArrayStorageBindingLayout.size;
  callSiteBindingOffset =
      threadOriginBindingOffset +
      threadOriginBindings.size() * ThreadOriginBindingLayout.size;
  frameLocalBindingOffset =
      callSiteBindingOffset +
      callSiteBindings.size() * CallSiteBindingLayout.size;
  callDispatchBindingOffset =
      frameLocalBindingOffset +
      frameLocalBindings.size() * FrameLocalBindingLayout.size;
  classDispatchMethodBindingOffset =
      callDispatchBindingOffset +
      callDispatchBindings.size() * CallDispatchBindingLayout.size;
  classDispatchParentBindingOffset = classDispatchMethodBindingOffset +
                                     classDispatchMethodBindings.size() *
                                         ClassDispatchMethodBindingLayout.size;
  interfaceCallableOffset = classDispatchParentBindingOffset +
                            classDispatchParentBindings.size() *
                                ClassDispatchParentBindingLayout.size;
  interfaceInstanceOffset =
      interfaceCallableOffset +
      interfaceCallables.size() * InterfaceCallableLayout.size;
  interfaceCallableBindingOffset =
      interfaceInstanceOffset +
      interfaceInstances.size() * InterfaceInstanceLayout.size;
  interfaceCallBindingOffset =
      interfaceCallableBindingOffset +
      interfaceCallableBindings.size() * InterfaceCallableBindingLayout.size;
  callableSignatureBindingOffset =
      interfaceCallBindingOffset +
      interfaceCallBindings.size() * InterfaceCallBindingLayout.size;
  codeUnitScopeBindingOffset =
      callableSignatureBindingOffset +
      callableSignatureBindings.size() * CallableSignatureBindingLayout.size;
  initializerBindingOffset =
      codeUnitScopeBindingOffset +
      codeUnitScopeBindings.size() * CodeUnitScopeBindingLayout.size;
  expressionRootBindingOffset =
      initializerBindingOffset +
      initializerBindings.size() * InitializerBindingLayout.size;
  expressionTemplateOffset =
      expressionRootBindingOffset +
      expressionRoots.size() * ExpressionRootBindingLayout.size;
  expressionNodeOffset =
      expressionTemplateOffset +
      expressionTemplates.size() * ExpressionTemplateLayout.size;
  expressionOperandOffset =
      expressionNodeOffset + expressionNodes.size() * ExpressionNodeLayout.size;
  expressionLeafOffset =
      expressionOperandOffset +
      expressionOperands.size() * ExpressionOperandLayout.size;
  expressionBoundMemberOffset =
      expressionLeafOffset +
      expressionLeaves.size() * ExpressionLeafLayout.size;
  expressionLeafShapeOffset =
      expressionBoundMemberOffset +
      expressionBoundMembers.size() * ExpressionBoundMemberLayout.size;
  terminalDriverBindingOffset =
      expressionLeafShapeOffset +
      expressionLeafShapes.size() * ExpressionLeafShapeLayout.size;
  expressionAttributeOffset =
      terminalDriverBindingOffset +
      terminalDriverBindings.size() * TerminalDriverBindingLayout.size;
  expressionAttributeReverseOffset =
      expressionAttributeOffset +
      expressionAttributeRecords.size() * ExpressionAttributeLayout.size;
  relationIndexOffset = expressionAttributeReverseOffset +
                        expressionAttributeReverse.size() * sizeof(uint32_t);
  relationIndexDimensionOffset =
      relationIndexOffset + relationIndices.size() * RelationIndexLayout.size;
  relationIndexKeyOffset =
      relationIndexDimensionOffset +
      relationIndexDimensions.size() * RelationIndexDimensionLayout.size;
  relationIndexMemberOffset =
      relationIndexKeyOffset +
      relationIndexKeys.size() * RelationIndexKeyLayout.size;
  fixedPropertyOffset =
      relationIndexMemberOffset +
      relationIndexMembers.size() * RelationIndexMemberLayout.size;
  resolvedNetRunOffset =
      fixedPropertyOffset + fixedProperties.size() * FixedPropertyLayout.size;
  netDelayRunOffset =
      resolvedNetRunOffset + resolvedNetRuns.size() * ResolvedNetRunLayout.size;
  staticObjectOffset =
      netDelayRunOffset + netDelayRuns.size() * NetDelayRunLayout.size;
  definitionOffset =
      staticObjectOffset + staticObjects.size() * StaticObjectLayout.size;
  definitionBindingOffset =
      definitionOffset + definitions.size() * DefinitionLayout.size;
  definitionMemberOffset =
      definitionBindingOffset +
      definitionBindings.size() * DefinitionBindingLayout.size;
  definitionMemberRelationOffset =
      definitionMemberOffset +
      definitionMembers.size() * DefinitionMemberLayout.size;
  definitionMemberRelationTargetOffset =
      definitionMemberRelationOffset +
      definitionMemberRelations.size() * DefinitionMemberRelationLayout.size;
  definitionSpecializationOffset =
      definitionMemberRelationTargetOffset +
      definitionMemberRelationTargets.size() *
          DefinitionMemberRelationTargetLayout.size;
  definitionSpecializationBindingOffset =
      definitionSpecializationOffset +
      definitionSpecializations.size() * DefinitionSpecializationLayout.size;
  definitionParameterValueOffset =
      definitionSpecializationBindingOffset +
      definitionSpecializationBindings.size() *
          DefinitionSpecializationBindingLayout.size;
  definitionMemberEndpointOffset =
      definitionParameterValueOffset +
      definitionParameterValues.size() * DefinitionParameterValueLayout.size;
  definitionMemberInstanceRelationOffset =
      definitionMemberEndpointOffset +
      definitionMemberEndpoints.size() * DefinitionMemberEndpointLayout.size;
  definitionMemberInstanceRelationTargetOffset =
      definitionMemberInstanceRelationOffset +
      definitionMemberInstanceRelations.size() *
          DefinitionMemberInstanceRelationLayout.size;
  definitionMemberInstanceRelationInverseOffset =
      definitionMemberInstanceRelationTargetOffset +
      definitionMemberInstanceRelationTargets.size() *
          DefinitionMemberInstanceRelationTargetLayout.size;
  frozenValueOffset = definitionMemberInstanceRelationInverseOffset +
                      definitionMemberInstanceRelationInverses.size() *
                          DefinitionMemberInstanceRelationInverseLayout.size;
  frozenValueBindingOffset =
      frozenValueOffset + frozenValues.size() * FrozenValueLayout.size;
  frozenValuePayloadOffset =
      frozenValueBindingOffset +
      frozenValueBindings.size() * FrozenValueBindingLayout.size;
  stringOffset = frozenValuePayloadOffset + frozenValuePayload.size();
  output.resize(stringOffset, 0);
  return success();
}

LogicalResult DesignDatabaseSerializer::writeObjectTables() {
  DenseMap<uint64_t, SmallVector<uint64_t>> children;
  for (auto scope : scopes)
    if (auto parent = scope.getParent())
      children[*parent].push_back(scopeOffsets.lookup(scope.getId()));
  for (auto [index, object] : llvm::enumerate(objects))
    children[object.scope].push_back(objectOffset + index * ObjectLayout.size);
  DenseMap<uint64_t, uint64_t> nextSiblings;
  for (const auto &entry : children) {
    ArrayRef<uint64_t> siblings = entry.second;
    for (size_t index = 1; index < siblings.size(); ++index)
      nextSiblings[siblings[index - 1]] = siblings[index];
  }

  for (auto [index, scope] : llvm::enumerate(scopes)) {
    uint64_t self = scopeOffsets.lookup(scope.getId());
    ScopeWriter writer(output.data() + self);
    uint32_t packedKind = 0;
    uint32_t vpiKind = sim::vpiKindForScope(scope);
    if (!tryPackRecordKindPayload(RecordKind::Scope, vpiKind, packedKind)) {
      scope.emitOpError("scope record or VPI kind cannot be packed");
      return failure();
    }
    writer.setKindAndVPIKind(packedKind);
    writer.setCaps(
        TALOS_RT_DESIGN_CAP_ITERATE |
        (generatedInstanceScopes.contains(static_cast<uint32_t>(index))
             ? TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR
             : 0));
    writer.setID(scope.getId());
    writer.setParent(scope.getParent() ? scopeOffsets.lookup(*scope.getParent())
                                       : 0);
    writer.setFirstChild(
        children[scope.getId()].empty() ? 0 : children[scope.getId()][0]);
    writer.setNextSibling(nextSiblings.lookup(self));
    std::string generatedName = fallbackName("scope", scope.getId());
    StringRef name = scope.getHierarchicalName().value_or(
        scope.getDebugName().value_or(generatedName));
    writer.setName(stringOffset + intern(name));
    Source source = sourceFor(scope);
    writer.setSourceFile(
        source.file.empty() ? 0 : stringOffset + intern(source.file));
    writer.setSourceLineColumn(source.lineColumn);
  }
  for (auto [index, object] : llvm::enumerate(objects)) {
    uint64_t self = objectOffset + index * ObjectLayout.size;
    ObjectWriter writer(output.data() + self);
    uint32_t packedKind = 0;
    if (!tryPackRecordKindPayload(static_cast<RecordKind>(object.kind),
                                  object.vpiKind, packedKind)) {
      design.emitOpError("object record or VPI kind cannot be packed");
      return failure();
    }
    writer.setKindAndVPIKind(packedKind);
    writer.setCaps(object.caps);
    writer.setID(object.id);
    writer.setOwner(scopeOffsets.lookup(object.scope));
    writer.setNextSibling(nextSiblings.lookup(self));
    writer.setSourceFile(object.source.file.empty()
                             ? 0
                             : stringOffset + intern(object.source.file));
    writer.setName(stringOffset + intern(object.name));
    uint64_t width = 0;
    if (object.type) {
      uint32_t typeIndex = objectTypeIndices[index];
      width = *simulationWidth(object.type);
      writer.setType(typeOffset + uint64_t{typeIndex} * TypeLayout.size);
    } else {
      writer.setType(0);
      if (auto anchor =
              dyn_cast_or_null<sim::SimVPIObjectAnchorOp>(object.identity)) {
        if (DenseI64ArrayAttr ranges = anchor.getIndexRangesAttr()) {
          width = 1;
          ArrayRef<int64_t> values = ranges.asArrayRef();
          for (size_t dimension = 0; dimension != values.size();
               dimension += 2) {
            uint64_t ordinal = 0, extent = 0;
            if (!declaredIndexOrdinal(values[dimension], values[dimension + 1],
                                      values[dimension], ordinal, extent) ||
                extent > UINT64_MAX / width) {
              anchor.emitOpError("VPI array extent cannot be encoded");
              return failure();
            }
            width *= extent;
          }
        } else if (DenseI64ArrayAttr indices = anchor.getSparseIndicesAttr()) {
          width = indices.size();
        } else if (auto inputs = anchor.getPrimitiveInputCount()) {
          width = *inputs;
        }
      }
    }
    writer.setWidth(width);
    int64_t left = width == 0 ? 0 : static_cast<int64_t>(width - 1);
    int64_t right = 0;
    if (auto array = dyn_cast_if_present<sim::PackedArrayType>(object.type)) {
      left = array.getLeft();
      right = array.getRight();
    } else if (auto array =
                   dyn_cast_if_present<sim::UnpackedArrayType>(object.type)) {
      left = array.getLeft();
      right = array.getRight();
    } else if (auto anchor = dyn_cast_or_null<sim::SimVPIObjectAnchorOp>(
                   object.identity)) {
      if (DenseI64ArrayAttr ranges = anchor.getIndexRangesAttr();
          ranges && !ranges.empty()) {
        left = ranges.asArrayRef()[0];
        right = ranges.asArrayRef()[1];
      } else if (anchor.getSparseIndicesAttr()) {
        left = 0;
        right = 0;
      }
    }
    if ((profile & kDatabaseProfileWrite) &&
        isa_and_nonnull<sim::SimCodeUnitDeclOp>(object.identity))
      if (auto source =
              sim::get<sim::metadata::VpiPrimitiveDelaySource>(object.identity)) {
        auto gate = anchorsBySymbol.lookup(source.getValue());
        auto reference = anchorRefs.lookup(gate);
        if (!gate || reference.table != TableKind::Object ||
            reference.vpiKind != uint32_t(VPIObjectKind::Gate)) {
          object.identity->emitOpError(
              "primitive delay actor lacks its exact gate");
          return failure();
        }
        // A code unit has no numeric range. Keep the reverse witness in
        // its unused right field, independent of removable debug locations.
        right = int64_t(reference.index) + 1;
      }
    writer.setLeft(left);
    writer.setRight(right);
    uint64_t stateOffset = object.stateOffset;
    if ((profile & kDatabaseProfileWrite) &&
        object.vpiKind == uint32_t(VPIObjectKind::Gate))
      if (auto unit = sim::get<sim::metadata::VpiPrimitiveDelayCodeUnit>(
              object.identity)) {
        auto mapped = codeUnitObjectIndices.find(unit.getUInt());
        if (mapped == codeUnitObjectIndices.end()) {
          object.identity->emitOpError(
              "writable gate delay lacks its executable actor");
          return failure();
        }
        // Static gates have no state range. Reference the exact actor in
        // that unused field; zero continues to denote no write target.
        stateOffset = uint64_t(mapped->second) + 1;
      }
    writer.setStateOffset(stateOffset);
    writer.setSourceLineColumn(object.source.lineColumn);
  }
  for (auto [index, object] : llvm::enumerate(staticObjects)) {
    if (object.vpiKind > UINT16_MAX) {
      object.identity->emitError("compact VPI object kind exceeds 16 bits");
      return failure();
    }
    StaticObjectWriter writer(output.data() + staticObjectOffset +
                              index * StaticObjectLayout.size);
    writer.setID(object.id);
    writer.setScopeIndex(scopeIndices.lookup(object.scope));
    writer.setSourceFile(
        object.source.file.empty()
            ? 0
            : static_cast<uint32_t>(intern(object.source.file)));
    writer.setName(
        object.name.empty() ? 0 : static_cast<uint32_t>(intern(object.name)));
    writer.setSourceLine(static_cast<uint32_t>(object.source.lineColumn >> 32));
    writer.setSourceColumn(static_cast<uint32_t>(object.source.lineColumn));
    writer.setVPIKind(static_cast<uint16_t>(object.vpiKind));
    writer.setFlags(object.flags);
  }
  for (auto [index, entry] : llvm::enumerate(types)) {
    TypeWriter writer(output.data() + typeOffset + index * TypeLayout.size);
    writer.setRecordKind(static_cast<uint32_t>(RecordKind::Type));
    writer.setKindAndFlags(entry.kind | (entry.flags << 8));
    writer.setWidth(entry.width);
    writer.setLeft(entry.left);
    writer.setRight(entry.right);
    writer.setElement(entry.element == UINT32_MAX
                          ? 0
                          : typeOffset +
                                uint64_t{entry.element} * TypeLayout.size);
    writer.setFirstChild(entry.firstChild == UINT32_MAX
                             ? 0
                             : typeOffset + uint64_t{entry.firstChild} *
                                                TypeLayout.size);
    writer.setChildCount(entry.childCount);
    writer.setOrdinal(entry.ordinal);
    writer.setPackedOffset(entry.packedOffset);
    writer.setName(stringOffset + intern(entry.name));
  }
  for (auto [index, entry] : llvm::enumerate(statements)) {
    sim::SimStatementDeclOp statement = entry.declaration;
    auto scope = scopeIndices.find(statement.getScopeId());
    if (scope == scopeIndices.end()) {
      statement.emitOpError("statement reflection scope was not serialized");
      return failure();
    }
    uint32_t ownerIndex = UINT32_MAX;
    if (auto ownerID = statement.getCodeUnitId()) {
      auto owner = codeUnitObjectIndices.find(*ownerID);
      if (owner == codeUnitObjectIndices.end()) {
        statement.emitOpError("statement reflection owner was not serialized");
        return failure();
      }
      ownerIndex = owner->second;
    }
    StatementWriter writer(output.data() + statementOffset +
                           index * StatementLayout.size);
    writer.setID(statement.getId());
    writer.setOwnerObjectIndex(ownerIndex);
    writer.setScopeIndex(scope->second);
    writer.setParentIndex(
        statement.getParentId()
            ? statementIndices.lookup(*statement.getParentId())
            : UINT32_MAX);
    if (entry.source.file.empty()) {
      writer.setSourceFile(0);
      writer.setSourceLine(0);
      writer.setSourceColumn(0);
    } else {
      uint64_t relative = intern(entry.source.file);
      if (relative > UINT32_MAX) {
        statement.emitOpError("statement source string offset exceeds 32 bits");
        return failure();
      }
      writer.setSourceFile(static_cast<uint32_t>(relative));
      writer.setSourceLine(
          static_cast<uint32_t>(entry.source.lineColumn >> 32));
      writer.setSourceColumn(static_cast<uint32_t>(entry.source.lineColumn));
    }
    if (auto name = statement.getName()) {
      uint64_t relative = intern(*name);
      if (relative > UINT32_MAX) {
        statement.emitOpError("statement name string offset exceeds 32 bits");
        return failure();
      }
      writer.setName(static_cast<uint32_t>(relative));
    } else {
      writer.setName(0);
    }
    writer.setVPIKind(static_cast<uint16_t>(statement.getVpiKind()));
    uint16_t flags = 0;
    if (statement.getIsProtected())
      flags |= TALOS_RT_DESIGN_STATEMENT_PROTECTED;
    if (statement.getIsScope())
      flags |= TALOS_RT_DESIGN_STATEMENT_SCOPE;
    if (entry.hasGeneratedScope)
      flags |= statementGeneratedScope;
    if (auto properties =
            statement->getAttrOfType<sim::VPIPropertySetAttr>("vpi_properties"))
      for (Attribute attribute : properties.getProperties()) {
        auto property = cast<sim::VPIPropertyAttr>(attribute);
        uint32_t selector = property.getSelector().getInt();
        uint16_t flag = statementAssertionFlag(selector);
        if (flag) {
          flags |= statementAssertionTimingKnown;
          if (cast<IntegerAttr>(property.getValue()).getInt())
            flags |= flag;
        } else if (selector == 41 && statement.getVpiKind() ==
                                         uint32_t(VPIObjectKind::EventStmt)) {
          flags |= statementEventBlockingKnown;
          if (cast<BoolAttr>(property.getValue()).getValue())
            flags |= statementEventBlocking;
        } else if (selector == 603) {
          flags |= encodeStatementJoinType(
              cast<IntegerAttr>(property.getValue()).getUInt());
        }
      }
    writer.setFlags(flags);
  }
  for (auto [index, entry] : llvm::enumerate(statementSites)) {
    sim::SimStatementSiteDeclOp site = entry.declaration;
    auto statement = statementIndices.find(site.getStatementId());
    if (statement == statementIndices.end()) {
      site.emitOpError("statement site target was not serialized");
      return failure();
    }
    StatementSiteWriter writer(output.data() + statementSiteOffset +
                               index * StatementSiteLayout.size);
    writer.setID(site.getId());
    writer.setStatementIndex(statement->second);
    writer.setPhase(static_cast<uint16_t>(site.getPhase()));
    writer.setFlags(0);
  }
  for (auto [index, relation] : llvm::enumerate(relations)) {
    RelationWriter writer(output.data() + relationOffset +
                          index * RelationLayout.size);
    writer.setSourceIndex(relation.sourceIndex);
    writer.setTargetIndexAndTable(relation.targetIndexAndTable);
    writer.setOrdinal(relation.ordinal);
    writer.setSelector(relation.selector);
    writer.setSourceKindAndTable(relation.sourceKindAndTable);
  }
  return success();
}

void DesignDatabaseSerializer::writeSemanticAndBindingTables() {
  if (hasSemanticDirectory) {
    SemanticDirectoryWriter writer(output.data() + semanticDirectoryOffset);
    writer.setSemanticTypeOffset(semanticTypeOffset);
    writer.setSemanticTypeCount(semanticTypes.size());
    writer.setSemanticTypeEdgeOffset(semanticTypeEdgeOffset);
    writer.setSemanticTypeEdgeCount(semanticTypeEdges.size());
    writer.setSemanticRootBindingOffset(semanticRootBindingOffset);
    writer.setSemanticRootBindingCount(semanticRootBindings.size());
    writer.setClassTypeBindingOffset(classTypeBindingOffset);
    writer.setClassTypeBindingCount(classTypeBindings.size());
    writer.setSemanticClassBindingOffset(semanticClassBindingOffset);
    writer.setSemanticClassBindingCount(semanticClassBindings.size());
    writer.setClassMemberBindingOffset(classMemberBindingOffset);
    writer.setClassMemberBindingCount(classMemberBindings.size());
    writer.setModportBindingOffset(modportBindingOffset);
    writer.setModportBindingCount(modportBindings.size());
    writer.setMailboxElementBindingOffset(0);
    writer.setMailboxElementBindingCount(0);
    writer.setBoxTypeBindingOffset(boxTypeBindingOffset);
    writer.setBoxTypeBindingCount(boxTypeBindings.size());
    writer.setValueElementBindingOffset(valueElementBindingOffset);
    writer.setValueElementBindingCount(valueElementBindings.size());
    writer.setEventBindingOffset(eventBindingOffset);
    writer.setEventBindingCount(eventBindings.size());
    writer.setEventArrayStorageBindingOffset(eventArrayStorageBindingOffset);
    writer.setEventArrayStorageBindingCount(eventArrayStorageBindings.size());
    writer.setThreadOriginBindingOffset(threadOriginBindingOffset);
    writer.setThreadOriginBindingCount(threadOriginBindings.size());
    writer.setCallSiteBindingOffset(callSiteBindingOffset);
    writer.setCallSiteBindingCount(callSiteBindings.size());
    writer.setFrameLocalBindingOffset(frameLocalBindingOffset);
    writer.setFrameLocalBindingCount(frameLocalBindings.size());
    writer.setCallDispatchBindingOffset(callDispatchBindingOffset);
    writer.setCallDispatchBindingCount(callDispatchBindings.size());
    writer.setClassDispatchMethodBindingOffset(
        classDispatchMethodBindingOffset);
    writer.setClassDispatchMethodBindingCount(
        classDispatchMethodBindings.size());
    writer.setClassDispatchParentBindingOffset(
        classDispatchParentBindingOffset);
    writer.setClassDispatchParentBindingCount(
        classDispatchParentBindings.size());
    writer.setInterfaceCallableOffset(interfaceCallableOffset);
    writer.setInterfaceCallableCount(interfaceCallables.size());
    writer.setInterfaceInstanceOffset(interfaceInstanceOffset);
    writer.setInterfaceInstanceCount(interfaceInstances.size());
    writer.setInterfaceCallableBindingOffset(interfaceCallableBindingOffset);
    writer.setInterfaceCallableBindingCount(interfaceCallableBindings.size());
    writer.setInterfaceCallBindingOffset(interfaceCallBindingOffset);
    writer.setInterfaceCallBindingCount(interfaceCallBindings.size());
    writer.setCallableSignatureBindingOffset(callableSignatureBindingOffset);
    writer.setCallableSignatureBindingCount(callableSignatureBindings.size());
    writer.setCodeUnitScopeBindingOffset(codeUnitScopeBindingOffset);
    writer.setCodeUnitScopeBindingCount(codeUnitScopeBindings.size());
    writer.setInitializerBindingOffset(initializerBindingOffset);
    writer.setInitializerBindingCount(initializerBindings.size());
    writer.setExpressionRootBindingOffset(expressionRootBindingOffset);
    writer.setExpressionRootBindingCount(expressionRoots.size());
    writer.setExpressionTemplateOffset(expressionTemplateOffset);
    writer.setExpressionTemplateCount(expressionTemplates.size());
    writer.setExpressionNodeOffset(expressionNodeOffset);
    writer.setExpressionNodeCount(expressionNodes.size());
    writer.setExpressionOperandOffset(expressionOperandOffset);
    writer.setExpressionOperandCount(expressionOperands.size());
    writer.setExpressionLeafOffset(expressionLeafOffset);
    writer.setExpressionLeafCount(expressionLeaves.size());
    writer.setExpressionBoundMemberOffset(expressionBoundMemberOffset);
    writer.setExpressionBoundMemberCount(expressionBoundMembers.size());
    writer.setExpressionLeafShapeOffset(expressionLeafShapeOffset);
    writer.setExpressionLeafShapeCount(expressionLeafShapes.size());
    writer.setTerminalDriverBindingOffset(terminalDriverBindingOffset);
    writer.setTerminalDriverBindingCount(terminalDriverBindings.size());
    if (!expressionAttributeRecords.empty()) {
      ExpressionAttributeDirectoryWriter extension(
          output.data() + semanticDirectoryOffset +
          SemanticDirectoryLayout.size);
      extension.setOffset(expressionAttributeOffset);
      extension.setCount(expressionAttributeRecords.size());
      extension.setReverseOffset(expressionAttributeReverseOffset);
    }
    if (!coverageScopeBindings.empty()) {
      CoverageScopeDirectoryWriter directory(output.data() +
                                              coverageScopeDirectoryOffset);
      directory.setCount(coverageScopeBindings.size());
      uint8_t *rows = output.data() + coverageScopeDirectoryOffset +
                      CoverageScopeDirectoryLayout.size;
      for (auto [index, binding] : llvm::enumerate(coverageScopeBindings)) {
        CoverageScopeBindingWriter row(rows +
                                       index * CoverageScopeBindingLayout.size);
        row.setScopeIndex(binding.first);
        row.setCoverageID(binding.second);
      }
    }

    writer.setRelationIndexOffset(relationIndexOffset);
    writer.setRelationIndexCount(relationIndices.size());
    writer.setRelationIndexDimensionOffset(relationIndexDimensionOffset);
    writer.setRelationIndexDimensionCount(relationIndexDimensions.size());
    writer.setRelationIndexKeyOffset(relationIndexKeyOffset);
    writer.setRelationIndexKeyCount(relationIndexKeys.size());
    writer.setRelationIndexMemberOffset(relationIndexMemberOffset);
    writer.setRelationIndexMemberCount(relationIndexMembers.size());
    writer.setFixedPropertyOffset(fixedPropertyOffset);
    writer.setFixedPropertyCount(fixedProperties.size());
    writer.setResolvedNetRunOffset(resolvedNetRunOffset);
    writer.setResolvedNetRunCount(resolvedNetRuns.size());
    writer.setNetDelayRunOffset(netDelayRunOffset);
    writer.setNetDelayRunCount(netDelayRuns.size());
    writer.setStaticObjectOffset(staticObjectOffset);
    writer.setStaticObjectCount(staticObjects.size());
    writer.setDefinitionOffset(definitionOffset);
    writer.setDefinitionCount(definitions.size());
    writer.setDefinitionBindingOffset(definitionBindingOffset);
    writer.setDefinitionBindingCount(definitionBindings.size());
    writer.setDefinitionMemberOffset(definitionMemberOffset);
    writer.setDefinitionMemberCount(definitionMembers.size());
    writer.setDefinitionMemberRelationOffset(definitionMemberRelationOffset);
    writer.setDefinitionMemberRelationCount(definitionMemberRelations.size());
    writer.setDefinitionMemberRelationTargetOffset(
        definitionMemberRelationTargetOffset);
    writer.setDefinitionMemberRelationTargetCount(
        definitionMemberRelationTargets.size());
    writer.setDefinitionSpecializationOffset(definitionSpecializationOffset);
    writer.setDefinitionSpecializationCount(definitionSpecializations.size());
    writer.setDefinitionSpecializationBindingOffset(
        definitionSpecializationBindingOffset);
    writer.setDefinitionSpecializationBindingCount(
        definitionSpecializationBindings.size());
    writer.setDefinitionParameterValueOffset(definitionParameterValueOffset);
    writer.setDefinitionParameterValueCount(definitionParameterValues.size());
    writer.setDefinitionMemberEndpointOffset(definitionMemberEndpointOffset);
    writer.setDefinitionMemberEndpointCount(definitionMemberEndpoints.size());
    writer.setDefinitionMemberInstanceRelationOffset(
        definitionMemberInstanceRelationOffset);
    writer.setDefinitionMemberInstanceRelationCount(
        definitionMemberInstanceRelations.size());
    writer.setDefinitionMemberInstanceRelationTargetOffset(
        definitionMemberInstanceRelationTargetOffset);
    writer.setDefinitionMemberInstanceRelationTargetCount(
        definitionMemberInstanceRelationTargets.size());
    writer.setDefinitionMemberInstanceRelationInverseOffset(
        definitionMemberInstanceRelationInverseOffset);
    writer.setDefinitionMemberInstanceRelationInverseCount(
        definitionMemberInstanceRelationInverses.size());
    writer.setFrozenValueOffset(frozenValueOffset);
    writer.setFrozenValueCount(frozenValues.size());
    writer.setFrozenValueBindingOffset(frozenValueBindingOffset);
    writer.setFrozenValueBindingCount(frozenValueBindings.size());
    writer.setFrozenValuePayloadOffset(frozenValuePayloadOffset);
    writer.setFrozenValuePayloadSize(frozenValuePayload.size());
  }
  for (auto [index, entry] : llvm::enumerate(semanticTypes)) {
    SemanticTypeWriter writer(output.data() + semanticTypeOffset +
                              index * SemanticTypeLayout.size);
    uint32_t flags = static_cast<uint32_t>(entry.semantic.getKind());
    if (entry.semantic.getIsSigned())
      flags |= TALOS_RT_DESIGN_SEMANTIC_SIGNED;
    if (entry.semantic.getIsFourState())
      flags |= TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE;
    if (entry.semantic.getProjected() &&
        entry.semantic.getProjected().getValue())
      flags |= TALOS_RT_DESIGN_SEMANTIC_PROJECTED;
    // Scalar bit/logic/reg types have a one-bit intrinsic [0:0] range. Wider
    // direct integral nodes retain an explicit source packed dimension; an
    // explicitly ranged one-bit type remains a PackedArray node.
    bool directIntegralDimension = false;
    switch (entry.semantic.getKind()) {
    case sim::VPITypeKind::Bit:
    case sim::VPITypeKind::Logic:
    case sim::VPITypeKind::Reg: {
      ArrayRef<int64_t> range = entry.semantic.getRange().asArrayRef();
      directIntegralDimension = range[0] != range[1];
      break;
    }
    default:
      break;
    }
    if (entry.semantic.getKind() == sim::VPITypeKind::PackedArray ||
        entry.semantic.getKind() == sim::VPITypeKind::UnpackedArray ||
        directIntegralDimension)
      flags |= TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE;
    if (entry.semantic.getIsTagged() && entry.semantic.getIsTagged().getValue())
      flags |= TALOS_RT_DESIGN_SEMANTIC_TAGGED;
    if (entry.semantic.getIsSoft() && entry.semantic.getIsSoft().getValue())
      flags |= TALOS_RT_DESIGN_SEMANTIC_SOFT;
    if (entry.semantic.getWildcardIndex() &&
        entry.semantic.getWildcardIndex().getValue())
      flags |= TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX;
    flags |= entry.publicVPIKind
             << TALOS_RT_DESIGN_SEMANTIC_PUBLIC_VPI_KIND_SHIFT;
    writer.setKindAndFlags(flags);
    writer.setFirstEdge(entry.firstEdge);
    writer.setEdgeCount(entry.edgeCount);
    writer.setAliasObjectIndexAndTable(entry.aliasObject);
    writer.setIdentityTargetIndexAndTable(entry.identityTarget);
    writer.setName(
        entry.semantic.getName()
            ? static_cast<uint32_t>(intern(entry.semantic.getName().getValue()))
            : 0);
    writer.setModport(entry.semantic.getModport()
                          ? static_cast<uint32_t>(
                                intern(entry.semantic.getModport().getValue()))
                          : 0);
    writer.setQueueBound(
        entry.semantic.getQueueBound()
            ? static_cast<uint32_t>(
                  entry.semantic.getQueueBound().getValue().getZExtValue())
            : 0);
    ArrayRef<int64_t> range = entry.semantic.getRange().asArrayRef();
    writer.setLeft(range.empty() ? 0 : range[0]);
    writer.setRight(range.empty() ? 0 : range[1]);
    writer.setBitWidth(
        entry.semantic.getBitWidth()
            ? entry.semantic.getBitWidth().getValue().getZExtValue()
            : 0);
    writer.setTagBits(
        entry.semantic.getTagBits()
            ? entry.semantic.getTagBits().getValue().getZExtValue()
            : 0);
  }
  for (auto [index, entry] : llvm::enumerate(semanticTypeEdges)) {
    SemanticTypeEdgeWriter writer(output.data() + semanticTypeEdgeOffset +
                                  index * SemanticTypeEdgeLayout.size);
    writer.setChild(entry.child);
    writer.setRoleAndFlags(entry.role | (entry.flags << 8));
    writer.setOrdinal(entry.ordinal);
    writer.setName(
        entry.name.empty() ? 0 : static_cast<uint32_t>(intern(entry.name)));
    writer.setPackedOffset(entry.packedOffset);
  }
  for (auto [index, binding] : llvm::enumerate(classTypeBindings)) {
    ClassTypeBindingWriter writer(output.data() + classTypeBindingOffset +
                                  index * ClassTypeBindingLayout.size);
    writer.setClassID(binding.classID);
    writer.setTypespecIndexAndTable(binding.typespecIndexAndTable);
  }
  for (auto [index, binding] : llvm::enumerate(boxTypeBindings)) {
    BoxTypeBindingWriter writer(output.data() + boxTypeBindingOffset +
                                index * BoxTypeBindingLayout.size);
    writer.setID(binding.id);
    writer.setSemanticTypeIndex(binding.semanticType);
    writer.setPhysicalTypeIndex(binding.physicalType);
  }
  for (auto [index, binding] : llvm::enumerate(valueElementBindings)) {
    ValueElementBindingWriter writer(output.data() + valueElementBindingOffset +
                                     index * ValueElementBindingLayout.size);
    writer.setOwnerKind(static_cast<uint32_t>(binding.ownerKind));
    writer.setOwnerIndex(binding.ownerIndex);
    writer.setSemanticTypeIndex(binding.semanticType);
    writer.setPhysicalTypeIndex(binding.physicalType);
  }
  for (auto [index, binding] : llvm::enumerate(frameLocalBindings)) {
    FrameLocalBindingWriter writer(output.data() + frameLocalBindingOffset +
                                   index * FrameLocalBindingLayout.size);
    writer.setID(binding.id);
    writer.setObjectIndex(binding.object);
    writer.setOwnerCodeUnitIndex(binding.owner);
    writer.setScopeIndexAndTable(binding.scope);
    writer.setOrdinal(binding.ordinal);
  }
  for (auto [index, binding] : llvm::enumerate(initializerBindings)) {
    InitializerBindingWriter writer(output.data() + initializerBindingOffset +
                                    index * InitializerBindingLayout.size);
    writer.setCodeUnitID(binding.codeUnitID);
    writer.setSourceIndexAndTable(binding.source);
    writer.setReserved(0);
  }
  for (auto [index, binding] : llvm::enumerate(codeUnitScopeBindings)) {
    CodeUnitScopeBindingWriter writer(output.data() +
                                      codeUnitScopeBindingOffset +
                                      index * CodeUnitScopeBindingLayout.size);
    writer.setCodeUnitID(binding.codeUnitID);
    writer.setSourceIndexAndTable(binding.source);
    writer.setFlags(binding.flags);
  }
  for (auto [index, binding] : llvm::enumerate(callSiteBindings)) {
    CallSiteBindingWriter writer(output.data() + callSiteBindingOffset +
                                 index * CallSiteBindingLayout.size);
    writer.setID(binding.id);
    writer.setObjectIndexAndTable(binding.object);
    writer.setOwnerCodeUnitIndex(binding.owner);
    writer.setFlags(binding.flags);
    writer.setReserved(binding.userTaskSlot);
  }
  for (auto [index, binding] : llvm::enumerate(callDispatchBindings)) {
    CallDispatchBindingWriter writer(output.data() + callDispatchBindingOffset +
                                     index * CallDispatchBindingLayout.size);
    writer.setCallID(binding.callID);
    writer.setCodeUnitID(binding.codeUnitID);
    writer.setReceiverClassID(binding.receiverClassID);
    writer.setSlot(binding.slot);
    writer.setSignatureID(binding.signatureID);
  }
  for (auto [index, binding] : llvm::enumerate(classDispatchMethodBindings)) {
    ClassDispatchMethodBindingWriter writer(
        output.data() + classDispatchMethodBindingOffset +
        index * ClassDispatchMethodBindingLayout.size);
    writer.setClassID(binding.classID);
    writer.setSlot(binding.slot);
    writer.setSignatureID(binding.signatureID);
    writer.setCodeUnitIndex(binding.codeUnitIndex);
    writer.setFlags(binding.flags);
  }
  for (auto [index, binding] : llvm::enumerate(classDispatchParentBindings)) {
    ClassDispatchParentBindingWriter writer(
        output.data() + classDispatchParentBindingOffset +
        index * ClassDispatchParentBindingLayout.size);
    writer.setClassID(binding.classID);
    writer.setParentClassID(binding.parentClassID);
    writer.setKind(binding.kind);
    writer.setFlags(binding.flags);
  }
  for (auto [index, member] : llvm::enumerate(interfaceCallables)) {
    InterfaceCallableWriter writer(output.data() + interfaceCallableOffset +
                                   index * InterfaceCallableLayout.size);
    writer.setTypeIndexAndTable(member.nominal);
    writer.setNameOffset(stringOffsets.lookup(member.name));
    writer.setNameSize(member.name.size());
    writer.setKind(member.kind);
    writer.setFlags(member.flags);
    writer.setSignatureID(member.signature);
    writer.setReserved(0);
  }
  for (auto [index, binding] : llvm::enumerate(callableSignatureBindings)) {
    CallableSignatureBindingWriter writer(
        output.data() + callableSignatureBindingOffset +
        index * CallableSignatureBindingLayout.size);
    writer.setCodeUnitIndex(binding.unit);
    writer.setSignatureID(binding.signature);
    writer.setFlags(binding.flags);
  }
  for (auto [index, instance] : llvm::enumerate(interfaceInstances)) {
    InterfaceInstanceWriter writer(output.data() + interfaceInstanceOffset +
                                   index * InterfaceInstanceLayout.size);
    writer.setScopeIndex(instance.scope);
    writer.setTypeIndexAndTable(instance.nominal);
  }
  for (auto [index, binding] : llvm::enumerate(interfaceCallableBindings)) {
    InterfaceCallableBindingWriter writer(
        output.data() + interfaceCallableBindingOffset +
        index * InterfaceCallableBindingLayout.size);
    writer.setMemberIndex(binding.member);
    writer.setScopeIndex(binding.scope);
    writer.setDeclarationIndex(binding.declaration);
    writer.setImplementationIndex(binding.implementation);
  }
  for (auto [index, binding] : llvm::enumerate(interfaceCallBindings)) {
    InterfaceCallBindingWriter writer(output.data() +
                                      interfaceCallBindingOffset +
                                      index * InterfaceCallBindingLayout.size);
    writer.setCallID(binding.id);
    writer.setMemberIndex(binding.member);
    writer.setAccess(binding.access);
  }
  llvm::sort(threadOriginBindings, [](const auto &left, const auto &right) {
    return left.codeUnit < right.codeUnit;
  });
  for (auto [index, binding] : llvm::enumerate(threadOriginBindings)) {
    ThreadOriginBindingWriter writer(output.data() + threadOriginBindingOffset +
                                     index * ThreadOriginBindingLayout.size);
    writer.setCodeUnitID(binding.codeUnit);
    writer.setStatementIndex(binding.statement);
    writer.setReserved(0);
  }
  llvm::sort(eventArrayStorageBindings,
             [](const auto &left, const auto &right) {
               return left.array < right.array;
             });
  for (auto [index, binding] : llvm::enumerate(eventArrayStorageBindings)) {
    EventArrayStorageBindingWriter writer(
        output.data() + eventArrayStorageBindingOffset +
        index * EventArrayStorageBindingLayout.size);
    writer.setArrayIndexAndTable(binding.array);
    writer.setStorageIndex(binding.storage);
  }
  llvm::sort(eventBindings, [](const auto &left, const auto &right) {
    return left.event < right.event;
  });
  for (auto [index, binding] : llvm::enumerate(eventBindings)) {
    EventBindingWriter writer(output.data() + eventBindingOffset +
                              index * EventBindingLayout.size);
    writer.setEventIndexAndTable(binding.event);
    writer.setReserved(0);
    writer.setEventID(binding.id);
  }
  llvm::sort(modportBindings, [](const auto &left, const auto &right) {
    return left.modport < right.modport;
  });
  for (auto [index, binding] : llvm::enumerate(modportBindings)) {
    ModportBindingWriter writer(output.data() + modportBindingOffset +
                                index * ModportBindingLayout.size);
    writer.setModportIndexAndTable(binding.modport);
    writer.setScopeIndex(binding.scope);
    writer.setName(static_cast<uint32_t>(intern(binding.name)));
  }
  for (auto [index, binding] : llvm::enumerate(classMemberBindings)) {
    ClassMemberBindingWriter writer(output.data() + classMemberBindingOffset +
                                    index * ClassMemberBindingLayout.size);
    writer.setMemberIndexAndTable(binding.member);
    writer.setOwnerIndexAndTable(binding.owner);
    writer.setClassID(binding.classID);
    writer.setByteOffset(binding.byteOffset);
    writer.setStorageIndexAndTable(binding.storage);
    writer.setFlags(binding.flags);
    writer.setEventID(binding.eventID);
    writer.setName(static_cast<uint32_t>(intern(binding.name)));
  }
  for (auto [index, binding] : llvm::enumerate(semanticClassBindings)) {
    SemanticClassBindingWriter writer(output.data() +
                                      semanticClassBindingOffset +
                                      index * SemanticClassBindingLayout.size);
    writer.setSemanticType(binding.semanticType);
    writer.setTypespecIndexAndTable(binding.typespecIndexAndTable);
  }
  for (auto [index, binding] : llvm::enumerate(semanticRootBindings)) {
    SemanticRootBindingWriter writer(output.data() + semanticRootBindingOffset +
                                     index * SemanticRootBindingLayout.size);
    writer.setObjectIndexAndTable(binding.objectIndexAndTable);
    writer.setSemanticType(binding.semanticType);
  }
}

void DesignDatabaseSerializer::writeDefinitionExpressionAndPropertyTables() {
  for (auto [index, definition] : llvm::enumerate(definitions)) {
    DefinitionWriter writer(output.data() + definitionOffset +
                            index * DefinitionLayout.size);
    writer.setVPIKind(
        static_cast<uint16_t>(definition.declaration.getVpiKind()));
    auto declaration = definition.declaration;
    writer.setFlags(
        declaration.getPrimitiveType().value_or(encodeDefinitionDirectives(
            declaration.getDefaultNetType().value_or(0),
            declaration.getUnconnectedDrive().value_or(0))));
    writer.setName(static_cast<uint32_t>(
        intern(definition.declaration.getDefinitionName())));
    writer.setFile(definition.source.file.empty()
                       ? 0
                       : static_cast<uint32_t>(intern(definition.source.file)));
    writer.setLine(static_cast<uint32_t>(definition.source.lineColumn >> 32));
    writer.setFirstMember(definition.firstMember);
    writer.setMemberCount(definition.memberCount);
    writer.setFirstMemberRelation(definition.firstMemberRelation);
    writer.setMemberRelationCount(definition.memberRelationCount);
  }
  for (auto [index, binding] : llvm::enumerate(definitionBindings)) {
    DefinitionBindingWriter writer(output.data() + definitionBindingOffset +
                                   index * DefinitionBindingLayout.size);
    writer.setSourceIndexAndTable(binding.sourceIndexAndTable);
    writer.setDefinition(binding.definition);
    writer.setSpecialization(binding.specialization);
    writer.setFirstMemberEndpoint(binding.firstMemberEndpoint);
  }
  for (auto [index, member] : llvm::enumerate(definitionMembers)) {
    DefinitionMemberWriter writer(output.data() + definitionMemberOffset +
                                  index * DefinitionMemberLayout.size);
    writer.setName(member.declaration.getMemberName().empty()
                       ? 0
                       : static_cast<uint32_t>(
                             intern(member.declaration.getMemberName())));
    writer.setFile(member.source.file.empty()
                       ? 0
                       : static_cast<uint32_t>(intern(member.source.file)));
    writer.setLine(static_cast<uint32_t>(member.source.lineColumn >> 32));
    writer.setColumn(static_cast<uint32_t>(member.source.lineColumn));
    writer.setVPIKind(static_cast<uint16_t>(member.declaration.getVpiKind()));
    uint16_t flags =
        member.declaration.getDirectionAttr()
            ? static_cast<uint16_t>(member.declaration.getDirection().value())
            : 0;
    if (member.declaration.getIsLocalParam())
      flags |= 1u << 8;
    if (member.declaration.getHasExplicitParameterRange())
      flags |= 1u << 9;
    if (member.declaration.getUnavailableDefault())
      flags |= 1u << 10;
    if (member.declaration.getHasOriginalDefault())
      flags |= 1u << 11;
    if (member.declaration.getParamAssignByName())
      flags |= 1u;
    if (member.declaration.getParamAssignType())
      flags |= 2u;
    if (member.declaration.getParamAssignDefault())
      flags |= 4u;
    if (member.declaration.getUnavailableRhs())
      flags |= 1u << 10;
    if (member.declaration.getHasOriginalRhs())
      flags |= 1u << 11;
    writer.setFlags(flags);
  }
  for (auto [index, relation] : llvm::enumerate(definitionMemberRelations)) {
    DefinitionMemberRelationWriter writer(
        output.data() + definitionMemberRelationOffset +
        index * DefinitionMemberRelationLayout.size);
    writer.setSelector(relation.selector);
    writer.setFlags(0);
    writer.setFirstTarget(relation.firstTarget);
    writer.setTargetCount(relation.targetCount);
  }
  for (auto [index, member] :
       llvm::enumerate(definitionMemberRelationTargets)) {
    DefinitionMemberRelationTargetWriter writer(
        output.data() + definitionMemberRelationTargetOffset +
        index * DefinitionMemberRelationTargetLayout.size);
    writer.setMember(member);
  }
  for (auto [index, specialization] :
       llvm::enumerate(definitionSpecializations)) {
    DefinitionSpecializationWriter writer(
        output.data() + definitionSpecializationOffset +
        index * DefinitionSpecializationLayout.size);
    writer.setDefinition(specialization.definition);
    writer.setFirstBinding(specialization.firstBinding);
    writer.setBindingCount(specialization.bindingCount);
  }
  for (auto [index, binding] :
       llvm::enumerate(definitionSpecializationBindings)) {
    DefinitionSpecializationBindingWriter writer(
        output.data() + definitionSpecializationBindingOffset +
        index * DefinitionSpecializationBindingLayout.size);
    writer.setMember(binding.member);
    writer.setSemanticType(binding.semanticType);
  }
  for (auto [index, value] : llvm::enumerate(definitionParameterValues)) {
    DefinitionParameterValueWriter writer(
        output.data() + definitionParameterValueOffset +
        index * DefinitionParameterValueLayout.size);
    writer.setSpecializationBinding(value.binding);
    writer.setFrozenValue(value.value);
  }
  for (auto [index, endpoint] : llvm::enumerate(definitionMemberEndpoints)) {
    DefinitionMemberEndpointWriter writer(
        output.data() + definitionMemberEndpointOffset +
        index * DefinitionMemberEndpointLayout.size);
    writer.setTargetIndexAndTable(endpoint.targetIndexAndTable);
  }
  for (auto [index, relation] :
       llvm::enumerate(definitionMemberInstanceRelations)) {
    DefinitionMemberInstanceRelationWriter writer(
        output.data() + definitionMemberInstanceRelationOffset +
        index * DefinitionMemberInstanceRelationLayout.size);
    writer.setBinding(relation.binding);
    writer.setMemberAndFlags(relation.memberAndFlags);
    writer.setSelector(relation.selector);
    writer.setModeAndFlags(relation.modeAndFlags);
    writer.setFirstTarget(relation.firstTarget);
    writer.setTargetCount(relation.targetCount);
  }
  for (auto [index, target] :
       llvm::enumerate(definitionMemberInstanceRelationTargets)) {
    DefinitionMemberInstanceRelationTargetWriter writer(
        output.data() + definitionMemberInstanceRelationTargetOffset +
        index * DefinitionMemberInstanceRelationTargetLayout.size);
    writer.setTargetIndexAndTable(target);
  }
  for (auto [index, inverse] :
       llvm::enumerate(definitionMemberInstanceRelationInverses)) {
    DefinitionMemberInstanceRelationInverseWriter writer(
        output.data() + definitionMemberInstanceRelationInverseOffset +
        index * DefinitionMemberInstanceRelationInverseLayout.size);
    writer.setTarget(inverse.target);
  }
  for (auto [index, binding] : llvm::enumerate(terminalDriverBindings)) {
    TerminalDriverBindingWriter writer(
        output.data() + terminalDriverBindingOffset +
        index * TerminalDriverBindingLayout.size);
    writer.setTerminalIndexAndTable(binding.terminal);
    writer.setLowDriverIndex(binding.low);
    writer.setHighDriverIndex(binding.high);
    writer.setBitOffset(binding.bit);
  }
  for (auto [index, root] : llvm::enumerate(expressionRoots)) {
    ExpressionRootBindingWriter writer(
        output.data() + expressionRootBindingOffset +
        index * ExpressionRootBindingLayout.size);
    writer.setOwnerIndexAndTable(root.owner);
    writer.setTemplateIndex(root.templateIndex);
    writer.setFirstLeaf(root.mode & expressionRootConcreteTypeDefault
                            ? (root.source.file.empty()
                                   ? UINT32_MAX
                                   : uint32_t(intern(root.source.file)))
                            : root.firstLeaf);
    writer.setSelector(root.selector);
    writer.setMode(root.mode);
    writer.setOrdinal(root.ordinal);
  }
  for (auto [index, attribute] : llvm::enumerate(expressionAttributeRecords)) {
    ExpressionAttributeWriter writer(output.data() + expressionAttributeOffset +
                                     index * ExpressionAttributeLayout.size);
    writer.setRoot(attribute.root);
    writer.setNode(attribute.node);
    writer.setObject(attribute.object);
  }
  for (auto [index, row] : llvm::enumerate(expressionAttributeReverse))
    reflection::detail::writeU32LE(output.data() +
                                       expressionAttributeReverseOffset +
                                       index * sizeof(uint32_t),
                                   row);
  for (auto [index, recipe] : llvm::enumerate(expressionTemplates)) {
    ExpressionTemplateWriter writer(output.data() + expressionTemplateOffset +
                                    index * ExpressionTemplateLayout.size);
    writer.setDefinitionIndex(recipe.definition);
    writer.setFirstNode(recipe.firstNode);
    writer.setNodeCount(recipe.nodeCount);
    writer.setFirstOperand(recipe.firstOperand);
    writer.setOperandCount(recipe.operandCount);
    writer.setLeafCount(recipe.leafCount);
    writer.setFirstLeafShape(recipe.firstLeafShape);
  }
  for (auto [index, node] : llvm::enumerate(expressionNodes)) {
    ExpressionNodeWriter writer(output.data() + expressionNodeOffset +
                                index * ExpressionNodeLayout.size);
    writer.setKind(node.kind);
    writer.setCode(node.code);
    writer.setSemanticTypeIndex(node.semantic);
    writer.setFirstOperand(node.firstOperand);
    writer.setOperandCount(node.operandCount);
    writer.setFile(node.source.file.empty()
                       ? UINT32_MAX
                       : uint32_t(intern(node.source.file)));
    writer.setLine(node.source.lineColumn >> 32);
    writer.setColumn(node.source.lineColumn);
    // A source-only clocking reference shares this word with value nodes.
    writer.setFrozenValueIndex(
        node.clockingName ? uint32_t(intern(node.clockingName.getValue()))
                          : node.frozen);
  }
  for (auto [index, target] : llvm::enumerate(expressionOperands)) {
    ExpressionOperandWriter writer(output.data() + expressionOperandOffset +
                                   index * ExpressionOperandLayout.size);
    writer.setTarget(target);
  }
  for (auto [index, target] : llvm::enumerate(expressionLeaves)) {
    ExpressionLeafWriter writer(output.data() + expressionLeafOffset +
                                index * ExpressionLeafLayout.size);
    writer.setTarget(target);
  }
  for (auto [index, pair] : llvm::enumerate(expressionBoundMembers)) {
    ExpressionBoundMemberWriter writer(
        output.data() + expressionBoundMemberOffset +
        index * ExpressionBoundMemberLayout.size);
    writer.setDefinitionBindingIndex(pair.first);
    writer.setMemberIndex(pair.second);
  }
  for (auto [index, shape] : llvm::enumerate(expressionLeafShapes)) {
    ExpressionLeafShapeWriter writer(output.data() + expressionLeafShapeOffset +
                                     index * ExpressionLeafShapeLayout.size);
    writer.setSemanticTypeIndex(shape.semantic);
    writer.setKind(shape.kind);
    writer.setReserved(0);
    writer.setIdentifier(shape.identifier
                             ? uint32_t(intern(shape.identifier.getValue()))
                             : UINT32_MAX);
  }
  for (auto [index, frozen] : llvm::enumerate(frozenValues)) {
    FrozenValueWriter writer(output.data() + frozenValueOffset +
                             index * FrozenValueLayout.size);
    writer.setKindAndFlags(frozen.kindAndFlags);
    writer.setReserved(
        frozen.literalSpelling ? intern(frozen.literalSpelling.getValue()) : 0);
    writer.setBitWidth(frozen.bitWidth);
    writer.setPayloadOffset(frozen.payloadOffset);
    writer.setPayloadSize(frozen.payloadSize);
  }
  for (auto [index, binding] : llvm::enumerate(frozenValueBindings)) {
    FrozenValueBindingWriter writer(output.data() + frozenValueBindingOffset +
                                    index * FrozenValueBindingLayout.size);
    writer.setSourceIndexAndTable(binding.sourceIndexAndTable);
    writer.setValue(binding.value);
  }
  llvm::copy(frozenValuePayload, output.begin() + frozenValuePayloadOffset);
  for (auto [index, entry] : llvm::enumerate(relationIndices)) {
    RelationIndexWriter writer(output.data() + relationIndexOffset +
                               index * RelationIndexLayout.size);
    writer.setObjectIndex(entry.objectIndex);
    writer.setFirstDimension(entry.firstDimension);
    writer.setDimensionCount(entry.dimensionCount);
    writer.setFlags(entry.flags);
    writer.setFirstKey(entry.firstKey);
    writer.setFirstOrdinalKey(entry.firstOrdinalKey);
  }
  for (auto [index, entry] : llvm::enumerate(relationIndexDimensions)) {
    RelationIndexDimensionWriter writer(
        output.data() + relationIndexDimensionOffset +
        index * RelationIndexDimensionLayout.size);
    writer.setLeft(entry.left);
    writer.setRight(entry.right);
  }
  for (auto [index, entry] : llvm::enumerate(relationIndexKeys)) {
    RelationIndexKeyWriter writer(output.data() + relationIndexKeyOffset +
                                  index * RelationIndexKeyLayout.size);
    writer.setIndex(entry.index);
    writer.setOrdinal(entry.ordinal);
  }
  for (auto [index, entry] : llvm::enumerate(relationIndexMembers)) {
    RelationIndexMemberWriter writer(output.data() + relationIndexMemberOffset +
                                     index * RelationIndexMemberLayout.size);
    writer.setTargetIndexAndTable(entry.targetIndexAndTable);
    writer.setRelationIndex(entry.relationIndex);
    writer.setOrdinal(entry.ordinal);
  }
  for (auto [index, entry] : llvm::enumerate(fixedProperties)) {
    FixedPropertyWriter writer(output.data() + fixedPropertyOffset +
                               index * FixedPropertyLayout.size);
    writer.setSourceIndexAndTable(entry.sourceIndexAndTable);
    writer.setSelector(entry.selector);
    writer.setKindAndFlags(entry.kindAndFlags);
    writer.setPayload(entry.kindAndFlags == static_cast<uint16_t>(
                                                VPIPropertyValueKind::String)
                          ? stringOffset + intern(entry.stringPayload)
                          : entry.payload);
  }
  for (auto [index, entry] : llvm::enumerate(resolvedNetRuns)) {
    ResolvedNetRunWriter writer(output.data() + resolvedNetRunOffset +
                                index * ResolvedNetRunLayout.size);
    writer.setObjectIndex(entry.objectIndex);
    writer.setNetType(entry.netType);
    writer.setFirstBit(entry.firstBit);
    writer.setBitCount(entry.bitCount);
  }
  for (auto [index, entry] : llvm::enumerate(netDelayRuns)) {
    NetDelayRunWriter writer(output.data() + netDelayRunOffset +
                             index * NetDelayRunLayout.size);
    writer.setObjectIndex(entry.objectIndex);
    writer.setReserved(0);
    writer.setFirstBit(entry.firstBit);
    writer.setBitCount(entry.bitCount);
    writer.setRise(entry.delays[0]);
    writer.setFall(entry.delays[1]);
    writer.setThird(entry.delays[2]);
  }
}

LogicalResult DesignDatabaseSerializer::writeStringsIndexAndHeader() {
  llvm::append_range(output, strings);
  alignTo(output, 8);
  indexOffset = output.size();
  struct Index {
    uint64_t hash, name, record;
    std::string text;
  };
  SmallVector<Index> names;
  for (auto scope : scopes) {
    std::string generatedName = fallbackName("scope", scope.getId());
    StringRef name = scope.getHierarchicalName().value_or(
        scope.getDebugName().value_or(generatedName));
    names.push_back({stableHash(name), stringOffset + intern(name),
                     scopeOffsets.lookup(scope.getId()), name.str()});
  }
  for (auto [index, object] : llvm::enumerate(objects))
    if (object.indexName && !object.privatePath)
      names.push_back({stableHash(object.name),
                       stringOffset + intern(object.name),
                       objectOffset + index * ObjectLayout.size, object.name});
  for (auto [index, object] : llvm::enumerate(staticObjects))
    if (hasStaticLookupName(object))
      names.push_back(
          {stableHash(object.name), stringOffset + intern(object.name),
           staticObjectOffset + index * StaticObjectLayout.size, object.name});
  // A record with a private compiler path keeps an index entry only while no
  // other declaration has its display name. Such a record is a
  // compilation-unit member not already left out above, or an unnamed-block
  // item of an image without statements, which has no vpiScope relation.
  llvm::StringSet<> indexedTexts;
  for (const Index &entry : names)
    indexedTexts.insert(entry.text);
  for (auto [index, object] : llvm::enumerate(objects))
    if (object.indexName && object.privatePath &&
        indexedTexts.insert(object.name).second)
      names.push_back({stableHash(object.name),
                       stringOffset + intern(object.name),
                       objectOffset + index * ObjectLayout.size, object.name});
  llvm::sort(names, [](const Index &left, const Index &right) {
    return std::tie(left.hash, left.text) < std::tie(right.hash, right.text);
  });
  for (size_t index = 1; index < names.size(); ++index)
    if (names[index - 1].text == names[index].text) {
      design.emitOpError() << "duplicate hierarchical reflection name '"
                           << names[index].text << "'";
      return failure();
    }
  output.resize(indexOffset + names.size() * IndexLayout.size, 0);
  for (auto [index, entry] : llvm::enumerate(names)) {
    IndexWriter writer(output.data() + indexOffset + index * IndexLayout.size);
    writer.setHash(entry.hash);
    writer.setName(entry.name);
    writer.setRecord(entry.record);
  }
  using Header = talos_rt_design_database_header_v1;
  static constexpr char magic[] = TALOS_RT_DESIGN_DATABASE_MAGIC;
  static_assert(sizeof(magic) == sizeof(Header::magic));
  HeaderWriter writer(output.data());
  writer.setMagic(reinterpret_cast<const uint8_t *>(magic));
  writer.setVersion(TALOS_RT_VERSION);
  writer.setReserved(static_cast<uint32_t>(semanticDirectoryOffset));
  writer.setProfile(
      profile |
      (expressionAttributeRecords.empty() ? 0 : expressionAttributeProfile) |
      (coverageScopeBindings.empty() ? 0 : coverageScopeProfile));
  writer.setHeaderSize(HeaderLayout.size);
  writer.setImageSize(output.size());
  writer.setRoot(scopeOffsets.lookup(rootScope.getId()));
  writer.setScopeOffset(scopeOffset);
  writer.setScopeCount(scopes.size());
  writer.setObjectOffset(objectOffset);
  writer.setObjectCount(objects.size());
  writer.setTypeOffset(typeOffset);
  writer.setTypeCount(types.size());
  writer.setStringOffset(stringOffset);
  writer.setStringSize(strings.size());
  writer.setIndexOffset(indexOffset);
  writer.setIndexCount(names.size());
  writer.setStatementOffset(statementOffset);
  writer.setStatementCount(statements.size());
  writer.setStatementSiteOffset(statementSiteOffset);
  writer.setStatementSiteCount(statementSites.size());
  writer.setRelationOffset(relationOffset);
  writer.setRelationCount(relations.size());
  writer.setChecksum(checksum(output, field::HeaderChecksum));
  return success();
}

} // namespace talos::bytecode
