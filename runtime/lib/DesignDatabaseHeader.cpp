//===- DesignDatabaseHeader.cpp - Database image header -------------------===//
//
// The image header: magic, version, checksum, table extents and record
// capabilities, checked before any table is read.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseValidator.h"

using namespace talos::runtime::design;

namespace {

constexpr char kMagic[] = TALOS_RT_DESIGN_DATABASE_MAGIC;
static_assert(sizeof(kMagic) == sizeof(DatabaseHeader::magic));

bool rangesDisjoint(uint64_t leftOffset, uint64_t leftCount,
                    uint64_t leftStride, uint64_t rightOffset,
                    uint64_t rightCount, uint64_t rightStride) {
  if (leftCount == 0 || rightCount == 0)
    return true;
  uint64_t leftEnd = leftOffset + leftCount * leftStride;
  uint64_t rightEnd = rightOffset + rightCount * rightStride;
  return leftEnd <= rightOffset || rightEnd <= leftOffset;
}

uint64_t checksum(const uint8_t *data, uint64_t size) {
  // The checksum field is treated as zero while hashing.
  return talos_stable_image_checksum(data, static_cast<size_t>(size), 32);
}

} // namespace

bool design::parseHeader(const talos_rt_execution_descriptor_v1 *execution,
                         Database &database) {
  if (!execution || execution->version != TALOS_RT_VERSION ||
      (execution->flags & TALOS_RT_EXECUTION_HAS_DESIGN_DATABASE) == 0 ||
      !execution->design_database ||
      execution->design_database_size < kHeaderSize)
    return false;
  const uint8_t *data = execution->design_database;
  if (std::memcmp(data + offsetof(DatabaseHeader, magic), kMagic,
                  sizeof(kMagic)) != 0 ||
      read32(data + offsetof(DatabaseHeader, version)) != TALOS_RT_VERSION ||
      read32(data + offsetof(DatabaseHeader, header_size)) != kHeaderSize ||
      read64(data + offsetof(DatabaseHeader, image_size)) !=
          execution->design_database_size ||
      read64(data + offsetof(DatabaseHeader, checksum)) == 0 ||
      read64(data + offsetof(DatabaseHeader, checksum)) !=
          checksum(data, execution->design_database_size))
    return false;
  uint32_t semanticDirectory =
      read32(data + offsetof(DatabaseHeader, reserved));
  uint32_t profile = read32(data + offsetof(DatabaseHeader, profile));
  bool hasExpressionAttributes =
      (profile & talos::reflection::expressionAttributeProfile) != 0;
  bool hasCoverageScopes =
      (profile & talos::reflection::coverageScopeProfile) != 0;
  uint64_t semanticDirectorySize = semanticDirectoryBaseSize(profile);
  if ((hasExpressionAttributes || hasCoverageScopes) && !semanticDirectory)
    return false;
  if (hasCoverageScopes) {
    using namespace talos::reflection;
    uint64_t directory = semanticDirectory + semanticDirectorySize;
    if (!validRange(directory, 1, CoverageScopeDirectoryLayout.size,
                    execution->design_database_size))
      return false;
    uint64_t count =
        CoverageScopeDirectoryView(data + directory).getCount();
    uint64_t rows = directory + CoverageScopeDirectoryLayout.size;
    if (!count ||
        !validRange(rows, count,
                    CoverageScopeBindingLayout.size,
                    execution->design_database_size))
      return false;
    semanticDirectorySize += CoverageScopeDirectoryLayout.size +
                             count * CoverageScopeBindingLayout.size;
  }
  uint64_t semanticTypeOffset = 0, semanticTypeCount = 0;
  uint64_t semanticTypeEdgeOffset = 0, semanticTypeEdgeCount = 0;
  uint64_t semanticRootBindingOffset = 0, semanticRootBindingCount = 0;
  uint64_t classTypeBindingOffset = 0, classTypeBindingCount = 0;
  uint64_t semanticClassBindingOffset = 0, semanticClassBindingCount = 0;
  uint64_t classMemberBindingOffset = 0, classMemberBindingCount = 0;
  uint64_t modportBindingOffset = 0, modportBindingCount = 0;
  uint64_t mailboxElementBindingOffset = 0, mailboxElementBindingCount = 0;
  uint64_t boxTypeBindingOffset = 0, boxTypeBindingCount = 0;
  uint64_t valueElementBindingOffset = 0, valueElementBindingCount = 0;
  uint64_t eventBindingOffset = 0, eventBindingCount = 0;
  uint64_t eventArrayStorageBindingOffset = 0,
           eventArrayStorageBindingCount = 0;
  uint64_t threadOriginBindingOffset = 0, threadOriginBindingCount = 0;
  uint64_t callSiteBindingOffset = 0, callSiteBindingCount = 0;
  uint64_t frameLocalBindingOffset = 0, frameLocalBindingCount = 0;
  uint64_t callDispatchBindingOffset = 0, callDispatchBindingCount = 0;
  uint64_t classDispatchMethodBindingOffset = 0,
           classDispatchMethodBindingCount = 0;
  uint64_t classDispatchParentBindingOffset = 0,
           classDispatchParentBindingCount = 0;
  uint64_t interfaceCallableOffset = 0, interfaceCallableCount = 0;
  uint64_t interfaceInstanceOffset = 0, interfaceInstanceCount = 0;
  uint64_t interfaceCallableBindingOffset = 0,
           interfaceCallableBindingCount = 0;
  uint64_t interfaceCallBindingOffset = 0, interfaceCallBindingCount = 0;
  uint64_t callableSignatureBindingOffset = 0,
           callableSignatureBindingCount = 0;
  uint64_t codeUnitScopeBindingOffset = 0, codeUnitScopeBindingCount = 0;
  uint64_t initializerBindingOffset = 0, initializerBindingCount = 0;
  uint64_t expressionRootBindingOffset = 0, expressionRootBindingCount = 0;
  uint64_t expressionTemplateOffset = 0, expressionTemplateCount = 0;
  uint64_t expressionNodeOffset = 0, expressionNodeCount = 0;
  uint64_t expressionOperandOffset = 0, expressionOperandCount = 0;
  uint64_t expressionLeafOffset = 0, expressionLeafCount = 0;
  uint64_t expressionBoundMemberOffset = 0, expressionBoundMemberCount = 0;
  uint64_t expressionLeafShapeOffset = 0, expressionLeafShapeCount = 0;
  uint64_t terminalDriverBindingOffset = 0, terminalDriverBindingCount = 0;

  uint64_t relationIndexOffset = 0, relationIndexCount = 0;
  uint64_t relationIndexDimensionOffset = 0, relationIndexDimensionCount = 0;
  uint64_t relationIndexKeyOffset = 0, relationIndexKeyCount = 0;
  uint64_t relationIndexMemberOffset = 0, relationIndexMemberCount = 0;
  uint64_t fixedPropertyOffset = 0, fixedPropertyCount = 0;
  uint64_t resolvedNetRunOffset = 0, resolvedNetRunCount = 0;
  uint64_t netDelayRunOffset = 0, netDelayRunCount = 0;
  uint64_t staticObjectOffset = 0, staticObjectCount = 0;
  uint64_t definitionOffset = 0, definitionCount = 0;
  uint64_t definitionBindingOffset = 0, definitionBindingCount = 0;
  uint64_t definitionMemberOffset = 0, definitionMemberCount = 0;
  uint64_t definitionMemberRelationOffset = 0;
  uint64_t definitionMemberRelationCount = 0;
  uint64_t definitionMemberRelationTargetOffset = 0;
  uint64_t definitionMemberRelationTargetCount = 0;
  uint64_t definitionSpecializationOffset = 0;
  uint64_t definitionSpecializationCount = 0;
  uint64_t definitionSpecializationBindingOffset = 0;
  uint64_t definitionSpecializationBindingCount = 0;
  uint64_t definitionParameterValueOffset = 0;
  uint64_t definitionParameterValueCount = 0;
  uint64_t definitionMemberEndpointOffset = 0;
  uint64_t definitionMemberEndpointCount = 0;
  uint64_t definitionMemberInstanceRelationOffset = 0;
  uint64_t definitionMemberInstanceRelationCount = 0;
  uint64_t definitionMemberInstanceRelationTargetOffset = 0;
  uint64_t definitionMemberInstanceRelationTargetCount = 0;
  uint64_t definitionMemberInstanceRelationInverseOffset = 0;
  uint64_t definitionMemberInstanceRelationInverseCount = 0;
  uint64_t frozenValueOffset = 0, frozenValueCount = 0;
  uint64_t frozenValueBindingOffset = 0, frozenValueBindingCount = 0;
  uint64_t frozenValuePayloadOffset = 0, frozenValuePayloadSize = 0;
  if (semanticDirectory != 0) {
    if (!validRange(semanticDirectory, 1, semanticDirectorySize,
                    execution->design_database_size))
      return false;
    const uint8_t *directory = data + semanticDirectory;
    semanticTypeOffset = read64(directory);
    semanticTypeCount = read64(directory + 8);
    semanticTypeEdgeOffset = read64(directory + 16);
    semanticTypeEdgeCount = read64(directory + 24);
    semanticRootBindingOffset = read64(directory + 32);
    semanticRootBindingCount = read64(directory + 40);
    relationIndexOffset = read64(directory + 48);
    relationIndexCount = read64(directory + 56);
    relationIndexDimensionOffset = read64(directory + 64);
    relationIndexDimensionCount = read64(directory + 72);
    relationIndexKeyOffset = read64(directory + 80);
    relationIndexKeyCount = read64(directory + 88);
    relationIndexMemberOffset = read64(directory + 96);
    relationIndexMemberCount = read64(directory + 104);
    fixedPropertyOffset = read64(directory + 112);
    fixedPropertyCount = read64(directory + 120);
    resolvedNetRunOffset = read64(directory + 128);
    resolvedNetRunCount = read64(directory + 136);
    netDelayRunOffset = read64(directory + 144);
    netDelayRunCount = read64(directory + 152);
    staticObjectOffset = read64(directory + 160);
    staticObjectCount = read64(directory + 168);
    definitionOffset = read64(directory + 176);
    definitionCount = read64(directory + 184);
    definitionBindingOffset = read64(directory + 192);
    definitionBindingCount = read64(directory + 200);
    definitionMemberOffset = read64(directory + 208);
    definitionMemberCount = read64(directory + 216);
    definitionMemberRelationOffset = read64(directory + 224);
    definitionMemberRelationCount = read64(directory + 232);
    definitionMemberRelationTargetOffset = read64(directory + 240);
    definitionMemberRelationTargetCount = read64(directory + 248);
    definitionSpecializationOffset = read64(directory + 256);
    definitionSpecializationCount = read64(directory + 264);
    definitionSpecializationBindingOffset = read64(directory + 272);
    definitionSpecializationBindingCount = read64(directory + 280);
    definitionParameterValueOffset = read64(directory + 768);
    definitionParameterValueCount = read64(directory + 776);
    definitionMemberEndpointOffset = read64(directory + 288);
    definitionMemberEndpointCount = read64(directory + 296);
    definitionMemberInstanceRelationOffset = read64(directory + 304);
    definitionMemberInstanceRelationCount = read64(directory + 312);
    definitionMemberInstanceRelationTargetOffset = read64(directory + 320);
    definitionMemberInstanceRelationTargetCount = read64(directory + 328);
    definitionMemberInstanceRelationInverseOffset = read64(directory + 336);
    definitionMemberInstanceRelationInverseCount = read64(directory + 344);
    frozenValueOffset = read64(directory + 352);
    frozenValueCount = read64(directory + 360);
    frozenValueBindingOffset = read64(directory + 368);
    frozenValueBindingCount = read64(directory + 376);
    frozenValuePayloadOffset = read64(directory + 384);
    frozenValuePayloadSize = read64(directory + 392);
    talos::reflection::SemanticDirectoryView reader(directory);
    classTypeBindingOffset = reader.getClassTypeBindingOffset();
    classTypeBindingCount = reader.getClassTypeBindingCount();
    semanticClassBindingOffset = reader.getSemanticClassBindingOffset();
    semanticClassBindingCount = reader.getSemanticClassBindingCount();
    classMemberBindingOffset = reader.getClassMemberBindingOffset();
    classMemberBindingCount = reader.getClassMemberBindingCount();
    modportBindingOffset = reader.getModportBindingOffset();
    modportBindingCount = reader.getModportBindingCount();
    mailboxElementBindingOffset = reader.getMailboxElementBindingOffset();
    mailboxElementBindingCount = reader.getMailboxElementBindingCount();
    boxTypeBindingOffset = reader.getBoxTypeBindingOffset();
    boxTypeBindingCount = reader.getBoxTypeBindingCount();
    valueElementBindingOffset = reader.getValueElementBindingOffset();
    valueElementBindingCount = reader.getValueElementBindingCount();
    eventBindingOffset = reader.getEventBindingOffset();
    eventBindingCount = reader.getEventBindingCount();
    eventArrayStorageBindingOffset = reader.getEventArrayStorageBindingOffset();
    eventArrayStorageBindingCount = reader.getEventArrayStorageBindingCount();
    threadOriginBindingOffset = reader.getThreadOriginBindingOffset();
    threadOriginBindingCount = reader.getThreadOriginBindingCount();
    callSiteBindingOffset = reader.getCallSiteBindingOffset();
    callSiteBindingCount = reader.getCallSiteBindingCount();
    frameLocalBindingOffset = reader.getFrameLocalBindingOffset();
    frameLocalBindingCount = reader.getFrameLocalBindingCount();
    callDispatchBindingOffset = reader.getCallDispatchBindingOffset();
    callDispatchBindingCount = reader.getCallDispatchBindingCount();
    classDispatchMethodBindingOffset =
        reader.getClassDispatchMethodBindingOffset();
    classDispatchMethodBindingCount =
        reader.getClassDispatchMethodBindingCount();
    classDispatchParentBindingOffset =
        reader.getClassDispatchParentBindingOffset();
    classDispatchParentBindingCount =
        reader.getClassDispatchParentBindingCount();
    interfaceCallableOffset = reader.getInterfaceCallableOffset();
    interfaceCallableCount = reader.getInterfaceCallableCount();
    interfaceInstanceOffset = reader.getInterfaceInstanceOffset();
    interfaceInstanceCount = reader.getInterfaceInstanceCount();
    interfaceCallableBindingOffset = reader.getInterfaceCallableBindingOffset();
    interfaceCallableBindingCount = reader.getInterfaceCallableBindingCount();
    interfaceCallBindingOffset = reader.getInterfaceCallBindingOffset();
    interfaceCallBindingCount = reader.getInterfaceCallBindingCount();
    callableSignatureBindingOffset = reader.getCallableSignatureBindingOffset();
    codeUnitScopeBindingOffset = reader.getCodeUnitScopeBindingOffset();
    callableSignatureBindingCount = reader.getCallableSignatureBindingCount();
    codeUnitScopeBindingCount = reader.getCodeUnitScopeBindingCount();
    initializerBindingOffset = reader.getInitializerBindingOffset();
    initializerBindingCount = reader.getInitializerBindingCount();
    expressionRootBindingOffset = reader.getExpressionRootBindingOffset();
    expressionRootBindingCount = reader.getExpressionRootBindingCount();
    expressionTemplateOffset = reader.getExpressionTemplateOffset();
    expressionTemplateCount = reader.getExpressionTemplateCount();
    expressionNodeOffset = reader.getExpressionNodeOffset();
    expressionNodeCount = reader.getExpressionNodeCount();
    expressionOperandOffset = reader.getExpressionOperandOffset();
    expressionOperandCount = reader.getExpressionOperandCount();
    expressionLeafOffset = reader.getExpressionLeafOffset();
    expressionLeafCount = reader.getExpressionLeafCount();
    expressionBoundMemberOffset = reader.getExpressionBoundMemberOffset();
    expressionBoundMemberCount = reader.getExpressionBoundMemberCount();
    expressionLeafShapeOffset = reader.getExpressionLeafShapeOffset();
    expressionLeafShapeCount = reader.getExpressionLeafShapeCount();
    terminalDriverBindingOffset = reader.getTerminalDriverBindingOffset();
    terminalDriverBindingCount = reader.getTerminalDriverBindingCount();
  }
  database = {data,
              execution->design_database_size,
              profile,
              read64(data + offsetof(DatabaseHeader, root_offset)),
              read64(data + offsetof(DatabaseHeader, scope_offset)),
              read64(data + offsetof(DatabaseHeader, scope_count)),
              read64(data + offsetof(DatabaseHeader, object_offset)),
              read64(data + offsetof(DatabaseHeader, object_count)),
              read64(data + offsetof(DatabaseHeader, type_offset)),
              read64(data + offsetof(DatabaseHeader, type_count)),
              read64(data + offsetof(DatabaseHeader, string_offset)),
              read64(data + offsetof(DatabaseHeader, string_size)),
              read64(data + offsetof(DatabaseHeader, index_offset)),
              read64(data + offsetof(DatabaseHeader, index_count)),
              read64(data + offsetof(DatabaseHeader, statement_offset)),
              read64(data + offsetof(DatabaseHeader, statement_count)),
              read64(data + offsetof(DatabaseHeader, statement_site_offset)),
              read64(data + offsetof(DatabaseHeader, statement_site_count)),
              read64(data + offsetof(DatabaseHeader, relation_offset)),
              read64(data + offsetof(DatabaseHeader, relation_count)),
              semanticTypeOffset,
              semanticTypeCount,
              semanticTypeEdgeOffset,
              semanticTypeEdgeCount,
              semanticRootBindingOffset,
              semanticRootBindingCount,
              classTypeBindingOffset,
              classTypeBindingCount,
              semanticClassBindingOffset,
              semanticClassBindingCount,
              classMemberBindingOffset,
              classMemberBindingCount,
              modportBindingOffset,
              modportBindingCount,
              mailboxElementBindingOffset,
              mailboxElementBindingCount,
              boxTypeBindingOffset,
              boxTypeBindingCount,
              valueElementBindingOffset,
              valueElementBindingCount,
              eventBindingOffset,
              eventBindingCount,
              eventArrayStorageBindingOffset,
              eventArrayStorageBindingCount,
              threadOriginBindingOffset,
              threadOriginBindingCount,
              callSiteBindingOffset,
              callSiteBindingCount,
              frameLocalBindingOffset,
              frameLocalBindingCount,
              callDispatchBindingOffset,
              callDispatchBindingCount,
              classDispatchMethodBindingOffset,
              classDispatchMethodBindingCount,
              classDispatchParentBindingOffset,
              classDispatchParentBindingCount,
              interfaceCallableOffset,
              interfaceCallableCount,
              interfaceInstanceOffset,
              interfaceInstanceCount,
              interfaceCallableBindingOffset,
              interfaceCallableBindingCount,
              interfaceCallBindingOffset,
              interfaceCallBindingCount,
              callableSignatureBindingOffset,
              callableSignatureBindingCount,
              codeUnitScopeBindingOffset,
              codeUnitScopeBindingCount,
              initializerBindingOffset,
              initializerBindingCount,
              expressionRootBindingOffset,
              expressionRootBindingCount,
              expressionTemplateOffset,
              expressionTemplateCount,
              expressionNodeOffset,
              expressionNodeCount,
              expressionOperandOffset,
              expressionOperandCount,
              expressionLeafOffset,
              expressionLeafCount,
              expressionBoundMemberOffset,
              expressionBoundMemberCount,
              expressionLeafShapeOffset,
              expressionLeafShapeCount,
              terminalDriverBindingOffset,
              terminalDriverBindingCount,

              relationIndexOffset,
              relationIndexCount,
              relationIndexDimensionOffset,
              relationIndexDimensionCount,
              relationIndexKeyOffset,
              relationIndexKeyCount,
              relationIndexMemberOffset,
              relationIndexMemberCount,
              fixedPropertyOffset,
              fixedPropertyCount,
              resolvedNetRunOffset,
              resolvedNetRunCount,
              netDelayRunOffset,
              netDelayRunCount,
              staticObjectOffset,
              staticObjectCount,
              definitionOffset,
              definitionCount,
              definitionBindingOffset,
              definitionBindingCount,
              definitionMemberOffset,
              definitionMemberCount,
              definitionMemberRelationOffset,
              definitionMemberRelationCount,
              definitionMemberRelationTargetOffset,
              definitionMemberRelationTargetCount,
              definitionSpecializationOffset,
              definitionSpecializationCount,
              definitionSpecializationBindingOffset,
              definitionSpecializationBindingCount,
              definitionParameterValueOffset,
              definitionParameterValueCount,
              definitionMemberEndpointOffset,
              definitionMemberEndpointCount,
              definitionMemberInstanceRelationOffset,
              definitionMemberInstanceRelationCount,
              definitionMemberInstanceRelationTargetOffset,
              definitionMemberInstanceRelationTargetCount,
              definitionMemberInstanceRelationInverseOffset,
              definitionMemberInstanceRelationInverseCount,
              frozenValueOffset,
              frozenValueCount,
              frozenValueBindingOffset,
              frozenValueBindingCount,
              frozenValuePayloadOffset,
              frozenValuePayloadSize,
              execution->state_bit_count};
  if (hasExpressionAttributes) {
    talos::reflection::ExpressionAttributeDirectoryView extension(
        data + semanticDirectory +
        talos::reflection::SemanticDirectoryLayout.size);
    database.expressionAttributes = extension.getOffset();
    database.expressionAttributeCount = extension.getCount();
    database.expressionAttributeReverse = extension.getReverseOffset();
    if (!database.expressionAttributeCount ||
        database.expressionAttributeCount > UINT32_MAX)
      return false;
  }
  if (semanticDirectory != 0) {
    struct Section {
      uint64_t offset;
      uint64_t count;
      uint64_t stride;
    };
    const Section sections[] = {
        {database.scopes, database.scopeCount, kScopeSize},
        {database.objects, database.objectCount, kObjectSize},
        {database.types, database.typeCount, kTypeSize},
        {database.strings, database.stringSize, 1},
        {database.index, database.indexCount, kIndexSize},
        {database.statements, database.statementCount, kStatementSize},
        {database.statementSites, database.statementSiteCount,
         kStatementSiteSize},
        {database.relations, database.relationCount, kRelationSize},
        {database.semanticTypes, database.semanticTypeCount, kSemanticTypeSize},
        {database.semanticTypeEdges, database.semanticTypeEdgeCount,
         kSemanticTypeEdgeSize},
        {database.semanticRootBindings, database.semanticRootBindingCount,
         kSemanticRootBindingSize},
        {database.classTypeBindings, database.classTypeBindingCount,
         kClassTypeBindingSize},
        {database.semanticClassBindings, database.semanticClassBindingCount,
         kSemanticClassBindingSize},
        {database.classMemberBindings, database.classMemberBindingCount,
         kClassMemberBindingSize},
        {database.modportBindings, database.modportBindingCount,
         kModportBindingSize},
        {database.mailboxElementBindings, database.mailboxElementBindingCount,
         kMailboxElementBindingSize},
        {database.boxTypeBindings, database.boxTypeBindingCount,
         kBoxTypeBindingSize},
        {database.valueElementBindings, database.valueElementBindingCount,
         kValueElementBindingSize},
        {database.eventBindings, database.eventBindingCount, kEventBindingSize},
        {database.eventArrayStorageBindings,
         database.eventArrayStorageBindingCount, kEventArrayStorageBindingSize},
        {database.threadOriginBindings, database.threadOriginBindingCount,
         kThreadOriginBindingSize},
        {database.callSiteBindings, database.callSiteBindingCount,
         kCallSiteBindingSize},
        {database.frameLocalBindings, database.frameLocalBindingCount,
         kFrameLocalBindingSize},
        {database.callDispatchBindings, database.callDispatchBindingCount,
         kCallDispatchBindingSize},
        {database.classDispatchMethodBindings,
         database.classDispatchMethodBindingCount,
         kClassDispatchMethodBindingSize},
        {database.classDispatchParentBindings,
         database.classDispatchParentBindingCount,
         kClassDispatchParentBindingSize},
        {database.interfaceCallables, database.interfaceCallableCount,
         kInterfaceCallableSize},
        {database.interfaceInstances, database.interfaceInstanceCount,
         kInterfaceInstanceSize},
        {database.interfaceCallableBindings,
         database.interfaceCallableBindingCount, kInterfaceCallableBindingSize},
        {database.interfaceCallBindings, database.interfaceCallBindingCount,
         kInterfaceCallBindingSize},
        {database.callableSignatureBindings,
         database.callableSignatureBindingCount, kCallableSignatureBindingSize},
        {database.codeUnitScopeBindings, database.codeUnitScopeBindingCount,
         kCodeUnitScopeBindingSize},
        {database.initializerBindings, database.initializerBindingCount,
         kInitializerBindingSize},
        {database.expressionRootBindings, database.expressionRootBindingCount,
         kExpressionRootBindingSize},
        {database.expressionTemplates, database.expressionTemplateCount,
         kExpressionTemplateSize},
        {database.expressionNodes, database.expressionNodeCount,
         kExpressionNodeSize},
        {database.expressionOperands, database.expressionOperandCount,
         kExpressionOperandSize},
        {database.expressionLeaves, database.expressionLeafCount,
         kExpressionLeafSize},
        {database.expressionBoundMembers, database.expressionBoundMemberCount,
         kExpressionBoundMemberSize},
        {database.expressionLeafShapes, database.expressionLeafShapeCount,
         kExpressionLeafShapeSize},
        {database.terminalDriverBindings, database.terminalDriverBindingCount,
         kTerminalDriverBindingSize},
        {database.expressionAttributes, database.expressionAttributeCount,
         kExpressionAttributeSize},
        {database.expressionAttributeReverse, database.expressionAttributeCount,
         sizeof(uint32_t)},

        {database.relationIndices, database.relationIndexCount,
         kRelationIndexSize},
        {database.relationIndexDimensions, database.relationIndexDimensionCount,
         kRelationIndexDimensionSize},
        {database.relationIndexKeys, database.relationIndexKeyCount,
         kRelationIndexKeySize},
        {database.relationIndexMembers, database.relationIndexMemberCount,
         kRelationIndexMemberSize},
        {database.fixedProperties, database.fixedPropertyCount,
         kFixedPropertySize},
        {database.resolvedNetRuns, database.resolvedNetRunCount,
         kResolvedNetRunSize},
        {database.netDelayRuns, database.netDelayRunCount, kNetDelayRunSize},
        {database.staticObjects, database.staticObjectCount, kStaticObjectSize},
        {database.definitions, database.definitionCount, kDefinitionSize},
        {database.definitionBindings, database.definitionBindingCount,
         kDefinitionBindingSize},
        {database.definitionMembers, database.definitionMemberCount,
         kDefinitionMemberSize},
        {database.definitionMemberRelations,
         database.definitionMemberRelationCount, kDefinitionMemberRelationSize},
        {database.definitionMemberRelationTargets,
         database.definitionMemberRelationTargetCount,
         kDefinitionMemberRelationTargetSize},
        {database.definitionSpecializations,
         database.definitionSpecializationCount, kDefinitionSpecializationSize},
        {database.definitionSpecializationBindings,
         database.definitionSpecializationBindingCount,
         kDefinitionSpecializationBindingSize},
        {database.definitionParameterValues,
         database.definitionParameterValueCount, kDefinitionParameterValueSize},
        {database.definitionMemberEndpoints,
         database.definitionMemberEndpointCount, kDefinitionMemberEndpointSize},
        {database.definitionMemberInstanceRelations,
         database.definitionMemberInstanceRelationCount,
         kDefinitionMemberInstanceRelationSize},
        {database.definitionMemberInstanceRelationTargets,
         database.definitionMemberInstanceRelationTargetCount,
         kDefinitionMemberInstanceRelationTargetSize},
        {database.definitionMemberInstanceRelationInverses,
         database.definitionMemberInstanceRelationInverseCount,
         kDefinitionMemberInstanceRelationInverseSize},
        {database.frozenValues, database.frozenValueCount, kFrozenValueSize},
        {database.frozenValueBindings, database.frozenValueBindingCount,
         kFrozenValueBindingSize},
        {database.frozenValuePayload, database.frozenValuePayloadSize, 1},
    };
    for (const Section &section : sections)
      if (!rangesDisjoint(semanticDirectory, 1, semanticDirectorySize,
                          section.offset, section.count, section.stride))
        return false;
  }
  uint32_t supportedProfile = TALOS_RT_DESIGN_PROFILE_READ |
                              TALOS_RT_DESIGN_PROFILE_WRITE |
                              talos::reflection::expressionAttributeProfile |
                              talos::reflection::coverageScopeProfile;
  if ((database.profile & ~supportedProfile) != 0 ||
      (database.profile & TALOS_RT_DESIGN_PROFILE_READ) == 0 ||
      ((database.profile & TALOS_RT_DESIGN_PROFILE_WRITE) != 0 &&
       (database.profile & TALOS_RT_DESIGN_PROFILE_READ) == 0) ||
      ((database.profile & TALOS_RT_DESIGN_PROFILE_READ) != 0) !=
          ((execution->flags & (TALOS_RT_EXECUTION_VPI_READ |
                                TALOS_RT_EXECUTION_WAVEFORM_METADATA)) != 0) ||
      ((database.profile & TALOS_RT_DESIGN_PROFILE_WRITE) != 0) !=
          ((execution->flags & TALOS_RT_EXECUTION_VPI_WRITE) != 0) ||
      // Without VPI, a waveform database's directory carries only the event
      // bindings of the named events it lists.
      ((execution->flags & TALOS_RT_EXECUTION_VPI_READ) == 0 &&
       ((semanticDirectory != 0) != (database.eventBindingCount != 0) ||
        database.statementCount != 0 || database.statementSiteCount != 0 ||
        database.relationCount != 0 || database.semanticTypeCount != 0 ||
        database.semanticTypeEdgeCount != 0 ||
        database.semanticRootBindingCount != 0 ||
        database.classTypeBindingCount != 0 ||
        database.semanticClassBindingCount != 0 ||
        database.classMemberBindingCount != 0 ||
        database.modportBindingCount != 0 ||
        database.mailboxElementBindingCount != 0 ||
        database.boxTypeBindingCount != 0 ||
        database.valueElementBindingCount != 0 ||
        database.eventArrayStorageBindingCount != 0 ||
        database.threadOriginBindingCount != 0 ||
        database.callSiteBindingCount != 0 ||
        database.frameLocalBindingCount != 0 ||
        database.callDispatchBindingCount != 0 ||
        database.classDispatchMethodBindingCount != 0 ||
        database.classDispatchParentBindingCount != 0 ||
        database.interfaceCallableCount != 0 ||
        database.interfaceInstanceCount != 0 ||
        database.interfaceCallableBindingCount != 0 ||
        database.interfaceCallBindingCount != 0 ||
        database.callableSignatureBindingCount != 0 ||
        database.codeUnitScopeBindingCount != 0 ||
        database.initializerBindingCount != 0 ||
        database.expressionRootBindingCount != 0 ||
        database.expressionTemplateCount != 0 ||
        database.expressionNodeCount != 0 ||
        database.expressionOperandCount != 0 ||
        database.expressionLeafCount != 0 ||
        database.expressionBoundMemberCount != 0 ||
        database.expressionLeafShapeCount != 0 ||
        database.terminalDriverBindingCount != 0 ||

        database.relationIndexCount != 0 ||
        database.relationIndexDimensionCount != 0 ||
        database.relationIndexKeyCount != 0 ||
        database.relationIndexMemberCount != 0 ||
        database.fixedPropertyCount != 0 || database.resolvedNetRunCount != 0 ||
        database.netDelayRunCount != 0 || database.staticObjectCount != 0 ||
        database.definitionCount != 0 || database.definitionBindingCount != 0 ||
        database.definitionMemberCount != 0 ||
        database.definitionMemberRelationCount != 0 ||
        database.definitionMemberRelationTargetCount != 0 ||
        database.definitionSpecializationCount != 0 ||
        database.definitionSpecializationBindingCount != 0 ||
        database.definitionParameterValueCount != 0 ||
        database.definitionMemberEndpointCount != 0 ||
        database.definitionMemberInstanceRelationCount != 0 ||
        database.definitionMemberInstanceRelationTargetCount != 0 ||
        database.definitionMemberInstanceRelationInverseCount != 0 ||
        database.frozenValueCount != 0 ||
        database.frozenValueBindingCount != 0 ||
        database.frozenValuePayloadSize != 0)) ||
      !validRange(database.scopes, database.scopeCount, kScopeSize,
                  database.size) ||
      !validRange(database.objects, database.objectCount, kObjectSize,
                  database.size) ||
      !validRange(database.types, database.typeCount, kTypeSize,
                  database.size) ||
      !validRange(database.strings, database.stringSize, 1, database.size) ||
      !validRange(database.index, database.indexCount, kIndexSize,
                  database.size) ||
      !validRange(database.statements, database.statementCount, kStatementSize,
                  database.size) ||
      !validRange(database.statementSites, database.statementSiteCount,
                  kStatementSiteSize, database.size) ||
      !validRange(database.relations, database.relationCount, kRelationSize,
                  database.size) ||
      !validRange(database.semanticTypes, database.semanticTypeCount,
                  kSemanticTypeSize, database.size) ||
      !validRange(database.semanticTypeEdges, database.semanticTypeEdgeCount,
                  kSemanticTypeEdgeSize, database.size) ||
      !validRange(database.semanticRootBindings,
                  database.semanticRootBindingCount, kSemanticRootBindingSize,
                  database.size) ||
      !validRange(database.classTypeBindings, database.classTypeBindingCount,
                  kClassTypeBindingSize, database.size) ||
      !validRange(database.semanticClassBindings,
                  database.semanticClassBindingCount, kSemanticClassBindingSize,
                  database.size) ||
      !validRange(database.classMemberBindings,
                  database.classMemberBindingCount, kClassMemberBindingSize,
                  database.size) ||
      !validRange(database.modportBindings, database.modportBindingCount,
                  kModportBindingSize, database.size) ||
      !validRange(database.boxTypeBindings, database.boxTypeBindingCount,
                  kBoxTypeBindingSize, database.size) ||
      !validRange(database.valueElementBindings,
                  database.valueElementBindingCount, kValueElementBindingSize,
                  database.size) ||
      !validRange(database.mailboxElementBindings,
                  database.mailboxElementBindingCount,
                  kMailboxElementBindingSize, database.size) ||
      !validRange(database.eventBindings, database.eventBindingCount,
                  kEventBindingSize, database.size) ||
      !validRange(database.eventArrayStorageBindings,
                  database.eventArrayStorageBindingCount,
                  kEventArrayStorageBindingSize, database.size) ||
      !validRange(database.threadOriginBindings,
                  database.threadOriginBindingCount, kThreadOriginBindingSize,
                  database.size) ||
      !validRange(database.callSiteBindings, database.callSiteBindingCount,
                  kCallSiteBindingSize, database.size) ||
      !validRange(database.frameLocalBindings, database.frameLocalBindingCount,
                  kFrameLocalBindingSize, database.size) ||
      !validRange(database.callDispatchBindings,
                  database.callDispatchBindingCount, kCallDispatchBindingSize,
                  database.size) ||
      !validRange(database.classDispatchMethodBindings,
                  database.classDispatchMethodBindingCount,
                  kClassDispatchMethodBindingSize, database.size) ||
      !validRange(database.classDispatchParentBindings,
                  database.classDispatchParentBindingCount,
                  kClassDispatchParentBindingSize, database.size) ||
      !validRange(database.interfaceCallables, database.interfaceCallableCount,
                  kInterfaceCallableSize, database.size) ||
      !validRange(database.interfaceInstances, database.interfaceInstanceCount,
                  kInterfaceInstanceSize, database.size) ||
      !validRange(database.interfaceCallableBindings,
                  database.interfaceCallableBindingCount,
                  kInterfaceCallableBindingSize, database.size) ||
      !validRange(database.interfaceCallBindings,
                  database.interfaceCallBindingCount, kInterfaceCallBindingSize,
                  database.size) ||
      !validRange(database.callableSignatureBindings,
                  database.callableSignatureBindingCount,
                  kCallableSignatureBindingSize, database.size) ||
      !validRange(database.codeUnitScopeBindings,
                  database.codeUnitScopeBindingCount, kCodeUnitScopeBindingSize,
                  database.size) ||
      !validRange(database.initializerBindings,
                  database.initializerBindingCount, kInitializerBindingSize,
                  database.size) ||
      !validRange(database.expressionRootBindings,
                  database.expressionRootBindingCount,
                  kExpressionRootBindingSize, database.size) ||
      !validRange(database.expressionTemplates,
                  database.expressionTemplateCount, kExpressionTemplateSize,
                  database.size) ||
      !validRange(database.expressionNodes, database.expressionNodeCount,
                  kExpressionNodeSize, database.size) ||
      !validRange(database.expressionOperands, database.expressionOperandCount,
                  kExpressionOperandSize, database.size) ||
      !validRange(database.expressionLeaves, database.expressionLeafCount,
                  kExpressionLeafSize, database.size) ||
      !validRange(database.expressionBoundMembers,
                  database.expressionBoundMemberCount,
                  kExpressionBoundMemberSize, database.size) ||
      !validRange(database.expressionLeafShapes,
                  database.expressionLeafShapeCount, kExpressionLeafShapeSize,
                  database.size) ||
      !validRange(database.terminalDriverBindings,
                  database.terminalDriverBindingCount,
                  kTerminalDriverBindingSize, database.size) ||
      !validRange(database.expressionAttributes,
                  database.expressionAttributeCount, kExpressionAttributeSize,
                  database.size) ||
      !validRange(database.expressionAttributeReverse,
                  database.expressionAttributeCount, sizeof(uint32_t),
                  database.size) ||

      !validRange(database.relationIndices, database.relationIndexCount,
                  kRelationIndexSize, database.size) ||
      !validRange(database.relationIndexDimensions,
                  database.relationIndexDimensionCount,
                  kRelationIndexDimensionSize, database.size) ||
      !validRange(database.relationIndexKeys, database.relationIndexKeyCount,
                  kRelationIndexKeySize, database.size) ||
      !validRange(database.relationIndexMembers,
                  database.relationIndexMemberCount, kRelationIndexMemberSize,
                  database.size) ||
      !validRange(database.fixedProperties, database.fixedPropertyCount,
                  kFixedPropertySize, database.size) ||
      !validRange(database.resolvedNetRuns, database.resolvedNetRunCount,
                  kResolvedNetRunSize, database.size) ||
      !validRange(database.netDelayRuns, database.netDelayRunCount,
                  kNetDelayRunSize, database.size) ||
      !validRange(database.staticObjects, database.staticObjectCount,
                  kStaticObjectSize, database.size) ||
      !validRange(database.definitions, database.definitionCount,
                  kDefinitionSize, database.size) ||
      !validRange(database.definitionBindings, database.definitionBindingCount,
                  kDefinitionBindingSize, database.size) ||
      !validRange(database.definitionMembers, database.definitionMemberCount,
                  kDefinitionMemberSize, database.size) ||
      !validRange(database.definitionMemberRelations,
                  database.definitionMemberRelationCount,
                  kDefinitionMemberRelationSize, database.size) ||
      !validRange(database.definitionMemberRelationTargets,
                  database.definitionMemberRelationTargetCount,
                  kDefinitionMemberRelationTargetSize, database.size) ||
      !validRange(database.definitionSpecializations,
                  database.definitionSpecializationCount,
                  kDefinitionSpecializationSize, database.size) ||
      !validRange(database.definitionSpecializationBindings,
                  database.definitionSpecializationBindingCount,
                  kDefinitionSpecializationBindingSize, database.size) ||
      !validRange(database.definitionParameterValues,
                  database.definitionParameterValueCount,
                  kDefinitionParameterValueSize, database.size) ||
      !validRange(database.definitionMemberEndpoints,
                  database.definitionMemberEndpointCount,
                  kDefinitionMemberEndpointSize, database.size) ||
      !validRange(database.definitionMemberInstanceRelations,
                  database.definitionMemberInstanceRelationCount,
                  kDefinitionMemberInstanceRelationSize, database.size) ||
      !validRange(database.definitionMemberInstanceRelationTargets,
                  database.definitionMemberInstanceRelationTargetCount,
                  kDefinitionMemberInstanceRelationTargetSize, database.size) ||
      !validRange(database.definitionMemberInstanceRelationInverses,
                  database.definitionMemberInstanceRelationInverseCount,
                  kDefinitionMemberInstanceRelationInverseSize,
                  database.size) ||
      !validRange(database.frozenValues, database.frozenValueCount,
                  kFrozenValueSize, database.size) ||
      !validRange(database.frozenValueBindings,
                  database.frozenValueBindingCount, kFrozenValueBindingSize,
                  database.size) ||
      !validRange(database.frozenValuePayload, database.frozenValuePayloadSize,
                  1, database.size) ||
      database.scopes < kHeaderSize || database.objects < kHeaderSize ||
      database.types < kHeaderSize || database.strings < kHeaderSize ||
      database.index < kHeaderSize || database.statements < kHeaderSize ||
      database.statementSites < kHeaderSize ||
      database.relations < kHeaderSize ||
      (database.semanticTypeCount != 0 &&
       database.semanticTypes < kHeaderSize) ||
      (database.semanticTypeEdgeCount != 0 &&
       database.semanticTypeEdges < kHeaderSize) ||
      (database.classTypeBindingCount != 0 &&
       database.classTypeBindings < kHeaderSize) ||
      (database.semanticClassBindingCount != 0 &&
       database.semanticClassBindings < kHeaderSize) ||
      (database.classMemberBindingCount != 0 &&
       database.classMemberBindings < kHeaderSize) ||
      (database.modportBindingCount != 0 &&
       database.modportBindings < kHeaderSize) ||
      (database.boxTypeBindingCount != 0 &&
       database.boxTypeBindings < kHeaderSize) ||
      (database.valueElementBindingCount != 0 &&
       database.valueElementBindings < kHeaderSize) ||
      (database.mailboxElementBindingCount != 0 &&
       database.mailboxElementBindings < kHeaderSize) ||
      (database.eventBindingCount != 0 &&
       database.eventBindings < kHeaderSize) ||
      (database.eventArrayStorageBindingCount != 0 &&
       database.eventArrayStorageBindings < kHeaderSize) ||
      (database.threadOriginBindingCount != 0 &&
       database.threadOriginBindings < kHeaderSize) ||
      (database.callSiteBindingCount != 0 &&
       database.callSiteBindings < kHeaderSize) ||
      (database.frameLocalBindingCount != 0 &&
       database.frameLocalBindings < kHeaderSize) ||
      (database.callDispatchBindingCount != 0 &&
       database.callDispatchBindings < kHeaderSize) ||
      (database.classDispatchMethodBindingCount != 0 &&
       database.classDispatchMethodBindings < kHeaderSize) ||
      (database.classDispatchParentBindingCount != 0 &&
       database.classDispatchParentBindings < kHeaderSize) ||
      (database.interfaceCallableCount != 0 &&
       database.interfaceCallables < kHeaderSize) ||
      (database.interfaceInstanceCount != 0 &&
       database.interfaceInstances < kHeaderSize) ||
      (database.interfaceCallableBindingCount != 0 &&
       database.interfaceCallableBindings < kHeaderSize) ||
      (database.interfaceCallBindingCount != 0 &&
       database.interfaceCallBindings < kHeaderSize) ||
      (database.callableSignatureBindingCount != 0 &&
       database.callableSignatureBindings < kHeaderSize) ||
      (database.codeUnitScopeBindingCount != 0 &&
       database.codeUnitScopeBindings < kHeaderSize) ||
      (database.initializerBindingCount != 0 &&
       database.initializerBindings < kHeaderSize) ||
      (database.expressionRootBindingCount != 0 &&
       database.expressionRootBindings < kHeaderSize) ||
      (database.expressionTemplateCount != 0 &&
       database.expressionTemplates < kHeaderSize) ||
      (database.expressionNodeCount != 0 &&
       database.expressionNodes < kHeaderSize) ||
      (database.expressionOperandCount != 0 &&
       database.expressionOperands < kHeaderSize) ||
      (database.expressionLeafCount != 0 &&
       database.expressionLeaves < kHeaderSize) ||
      (database.expressionBoundMemberCount != 0 &&
       database.expressionBoundMembers < kHeaderSize) ||
      (database.expressionLeafShapeCount != 0 &&
       database.expressionLeafShapes < kHeaderSize) ||
      (database.terminalDriverBindingCount != 0 &&
       database.terminalDriverBindings < kHeaderSize) ||
      (database.expressionAttributeCount != 0 &&
       (database.expressionAttributes < kHeaderSize ||
        database.expressionAttributeReverse < kHeaderSize)) ||

      (database.semanticRootBindingCount != 0 &&
       database.semanticRootBindings < kHeaderSize) ||
      (database.relationIndexCount != 0 &&
       database.relationIndices < kHeaderSize) ||
      (database.relationIndexDimensionCount != 0 &&
       database.relationIndexDimensions < kHeaderSize) ||
      (database.relationIndexKeyCount != 0 &&
       database.relationIndexKeys < kHeaderSize) ||
      (database.relationIndexMemberCount != 0 &&
       database.relationIndexMembers < kHeaderSize) ||
      ((database.fixedPropertyCount != 0 || database.fixedProperties != 0) &&
       database.fixedProperties < kHeaderSize) ||
      ((database.resolvedNetRunCount != 0 || database.resolvedNetRuns != 0) &&
       database.resolvedNetRuns < kHeaderSize) ||
      ((database.netDelayRunCount != 0 || database.netDelayRuns != 0) &&
       database.netDelayRuns < kHeaderSize) ||
      ((database.staticObjectCount != 0 || database.staticObjects != 0) &&
       database.staticObjects < kHeaderSize) ||
      ((database.definitionCount != 0 || database.definitions != 0) &&
       database.definitions < kHeaderSize) ||
      ((database.definitionBindingCount != 0 ||
        database.definitionBindings != 0) &&
       database.definitionBindings < kHeaderSize) ||
      ((database.definitionMemberCount != 0 ||
        database.definitionMembers != 0) &&
       database.definitionMembers < kHeaderSize) ||
      ((database.definitionMemberRelationCount != 0 ||
        database.definitionMemberRelations != 0) &&
       database.definitionMemberRelations < kHeaderSize) ||
      ((database.definitionMemberRelationTargetCount != 0 ||
        database.definitionMemberRelationTargets != 0) &&
       database.definitionMemberRelationTargets < kHeaderSize) ||
      ((database.definitionSpecializationCount != 0 ||
        database.definitionSpecializations != 0) &&
       database.definitionSpecializations < kHeaderSize) ||
      ((database.definitionSpecializationBindingCount != 0 ||
        database.definitionSpecializationBindings != 0) &&
       database.definitionSpecializationBindings < kHeaderSize) ||
      ((database.definitionParameterValueCount != 0 ||
        database.definitionParameterValues != 0) &&
       database.definitionParameterValues < kHeaderSize) ||
      ((database.definitionMemberEndpointCount != 0 ||
        database.definitionMemberEndpoints != 0) &&
       database.definitionMemberEndpoints < kHeaderSize) ||
      ((database.definitionMemberInstanceRelationCount != 0 ||
        database.definitionMemberInstanceRelations != 0) &&
       database.definitionMemberInstanceRelations < kHeaderSize) ||
      ((database.definitionMemberInstanceRelationTargetCount != 0 ||
        database.definitionMemberInstanceRelationTargets != 0) &&
       database.definitionMemberInstanceRelationTargets < kHeaderSize) ||
      ((database.definitionMemberInstanceRelationInverseCount != 0 ||
        database.definitionMemberInstanceRelationInverses != 0) &&
       database.definitionMemberInstanceRelationInverses < kHeaderSize) ||
      ((database.frozenValueCount != 0 || database.frozenValues != 0) &&
       database.frozenValues < kHeaderSize) ||
      ((database.frozenValueBindingCount != 0 ||
        database.frozenValueBindings != 0) &&
       database.frozenValueBindings < kHeaderSize) ||
      ((database.frozenValuePayloadSize != 0 ||
        database.frozenValuePayload != 0) &&
       database.frozenValuePayload < kHeaderSize) ||
      (semanticDirectory != 0 && semanticDirectory < kHeaderSize) ||
      database.size >= kVirtualForwardRelationTag || database.stringSize == 0 ||
      database.scopeCount > kVirtualScopeMask ||
      database.objectCount > UINT32_MAX ||
      database.statementCount > UINT32_MAX ||
      database.statementSiteCount > UINT32_MAX ||
      database.relationCount > UINT32_MAX ||
      database.semanticTypeCount > UINT32_MAX ||
      database.semanticTypeEdgeCount > UINT32_MAX ||
      database.semanticRootBindingCount > UINT32_MAX ||
      database.classTypeBindingCount > UINT32_MAX ||
      database.semanticClassBindingCount > UINT32_MAX ||
      database.classMemberBindingCount > UINT32_MAX ||
      database.modportBindingCount > UINT32_MAX ||
      database.mailboxElementBindingCount > UINT32_MAX ||
      database.boxTypeBindingCount > UINT32_MAX ||
      database.valueElementBindingCount > UINT32_MAX ||
      database.eventBindingCount > UINT32_MAX ||
      database.eventArrayStorageBindingCount > UINT32_MAX ||
      database.threadOriginBindingCount > UINT32_MAX ||
      database.callSiteBindingCount > UINT32_MAX ||
      database.frameLocalBindingCount > UINT32_MAX ||
      database.callDispatchBindingCount > UINT32_MAX ||
      database.classDispatchMethodBindingCount > UINT32_MAX ||
      database.classDispatchParentBindingCount > UINT32_MAX ||
      database.interfaceCallableCount > UINT32_MAX ||
      database.interfaceInstanceCount > UINT32_MAX ||
      database.interfaceCallableBindingCount > UINT32_MAX ||
      database.interfaceCallBindingCount > UINT32_MAX ||
      database.callableSignatureBindingCount > UINT32_MAX ||
      database.codeUnitScopeBindingCount > UINT32_MAX ||
      database.initializerBindingCount > UINT32_MAX ||
      database.expressionRootBindingCount >= (UINT32_C(1) << 30) ||
      database.expressionTemplateCount >= UINT32_MAX ||
      database.expressionNodeCount >= (UINT32_C(1) << 30) ||
      database.expressionOperandCount >= (UINT32_C(1) << 30) ||
      database.expressionLeafCount >= UINT32_MAX ||
      database.expressionBoundMemberCount >= (UINT32_C(1) << 30) ||
      database.expressionLeafShapeCount >= UINT32_MAX ||
      database.terminalDriverBindingCount > UINT32_MAX ||

      database.relationIndexCount > UINT32_MAX ||
      database.relationIndexDimensionCount > UINT32_MAX ||
      database.relationIndexKeyCount > UINT32_MAX ||
      database.relationIndexMemberCount > UINT32_MAX ||
      database.fixedPropertyCount > UINT32_MAX ||
      database.resolvedNetRunCount > UINT32_MAX ||
      database.netDelayRunCount > UINT32_MAX ||
      database.staticObjectCount > UINT32_MAX ||
      database.definitionCount > UINT32_MAX ||
      database.definitionBindingCount > uint64_t{kVirtualScopeMask} + 1 ||
      database.definitionMemberCount >= kVirtualRefObjectRelationFlag ||
      database.definitionMemberRelationCount > UINT32_MAX ||
      database.definitionMemberRelationTargetCount >=
          kVirtualInstanceRelationTargetFlag ||
      database.definitionSpecializationCount > UINT32_MAX ||
      database.definitionSpecializationBindingCount > UINT32_MAX ||
      database.definitionParameterValueCount > UINT32_MAX ||
      database.definitionMemberEndpointCount > UINT32_MAX ||
      database.definitionMemberEndpointCount >= kVirtualEndpointRelationFlag ||
      database.definitionMemberInstanceRelationCount > UINT32_MAX ||
      database.definitionMemberInstanceRelationTargetCount >=
          kVirtualInstanceRelationTargetFlag ||
      database.definitionMemberInstanceRelationInverseCount > UINT32_MAX ||
      database.frozenValueCount > UINT32_MAX ||
      database.frozenValueBindingCount > UINT32_MAX ||
      database.indexCount > database.scopeCount + database.objectCount +
                                database.staticObjectCount ||
      !rangesDisjoint(database.scopes, database.scopeCount, kScopeSize,
                      database.objects, database.objectCount, kObjectSize) ||
      !rangesDisjoint(database.scopes, database.scopeCount, kScopeSize,
                      database.types, database.typeCount, kTypeSize) ||
      !rangesDisjoint(database.scopes, database.scopeCount, kScopeSize,
                      database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.scopes, database.scopeCount, kScopeSize,
                      database.index, database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.objects, database.objectCount, kObjectSize,
                      database.types, database.typeCount, kTypeSize) ||
      !rangesDisjoint(database.objects, database.objectCount, kObjectSize,
                      database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.objects, database.objectCount, kObjectSize,
                      database.index, database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.types, database.typeCount, kTypeSize,
                      database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.types, database.typeCount, kTypeSize,
                      database.index, database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.strings, database.stringSize, 1, database.index,
                      database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.statementSites,
                      database.statementSiteCount, kStatementSiteSize) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.scopes, database.scopeCount,
                      kScopeSize) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.objects, database.objectCount,
                      kObjectSize) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.types, database.typeCount,
                      kTypeSize) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.strings, database.stringSize,
                      1) ||
      !rangesDisjoint(database.statements, database.statementCount,
                      kStatementSize, database.index, database.indexCount,
                      kIndexSize) ||
      !rangesDisjoint(database.statementSites, database.statementSiteCount,
                      kStatementSiteSize, database.scopes, database.scopeCount,
                      kScopeSize) ||
      !rangesDisjoint(database.statementSites, database.statementSiteCount,
                      kStatementSiteSize, database.objects,
                      database.objectCount, kObjectSize) ||
      !rangesDisjoint(database.statementSites, database.statementSiteCount,
                      kStatementSiteSize, database.types, database.typeCount,
                      kTypeSize) ||
      !rangesDisjoint(database.statementSites, database.statementSiteCount,
                      kStatementSiteSize, database.strings, database.stringSize,
                      1) ||
      !rangesDisjoint(database.statementSites, database.statementSiteCount,
                      kStatementSiteSize, database.index, database.indexCount,
                      kIndexSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.scopes, database.scopeCount, kScopeSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.objects, database.objectCount, kObjectSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.types, database.typeCount, kTypeSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.index, database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.statements, database.statementCount,
                      kStatementSize) ||
      !rangesDisjoint(database.relations, database.relationCount, kRelationSize,
                      database.statementSites, database.statementSiteCount,
                      kStatementSiteSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.scopes, database.scopeCount,
                      kScopeSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.objects, database.objectCount,
                      kObjectSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.types, database.typeCount,
                      kTypeSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.statements,
                      database.statementCount, kStatementSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.statementSites,
                      database.statementSiteCount, kStatementSiteSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.relations,
                      database.relationCount, kRelationSize) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.strings, database.stringSize,
                      1) ||
      !rangesDisjoint(database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize, database.index, database.indexCount,
                      kIndexSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.semanticTypes, database.semanticTypeCount,
                      kSemanticTypeSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.scopes, database.scopeCount, kScopeSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.objects, database.objectCount, kObjectSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.types, database.typeCount, kTypeSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.statements, database.statementCount,
                      kStatementSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.statementSites, database.statementSiteCount,
                      kStatementSiteSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.relations, database.relationCount,
                      kRelationSize) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize,
                      database.index, database.indexCount, kIndexSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.semanticTypes,
                      database.semanticTypeCount, kSemanticTypeSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.semanticTypeEdges,
                      database.semanticTypeEdgeCount, kSemanticTypeEdgeSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.scopes,
                      database.scopeCount, kScopeSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.objects,
                      database.objectCount, kObjectSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.types,
                      database.typeCount, kTypeSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.statements,
                      database.statementCount, kStatementSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.statementSites,
                      database.statementSiteCount, kStatementSiteSize) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.relations,
                      database.relationCount, kRelationSize) ||
      !rangesDisjoint(
          database.semanticRootBindings, database.semanticRootBindingCount,
          kSemanticRootBindingSize, database.strings, database.stringSize, 1) ||
      !rangesDisjoint(database.semanticRootBindings,
                      database.semanticRootBindingCount,
                      kSemanticRootBindingSize, database.index,
                      database.indexCount, kIndexSize))
    return false;
  struct Section {
    uint64_t offset;
    uint64_t count;
    uint64_t stride;
  };
  const Section sections[] = {
      {database.scopes, database.scopeCount, kScopeSize},
      {database.objects, database.objectCount, kObjectSize},
      {database.types, database.typeCount, kTypeSize},
      {database.strings, database.stringSize, 1},
      {database.index, database.indexCount, kIndexSize},
      {database.statements, database.statementCount, kStatementSize},
      {database.statementSites, database.statementSiteCount,
       kStatementSiteSize},
      {database.relations, database.relationCount, kRelationSize},
      {database.semanticTypes, database.semanticTypeCount, kSemanticTypeSize},
      {database.semanticTypeEdges, database.semanticTypeEdgeCount,
       kSemanticTypeEdgeSize},
      {database.semanticRootBindings, database.semanticRootBindingCount,
       kSemanticRootBindingSize},
      {database.classTypeBindings, database.classTypeBindingCount,
       kClassTypeBindingSize},
      {database.semanticClassBindings, database.semanticClassBindingCount,
       kSemanticClassBindingSize},
      {database.classMemberBindings, database.classMemberBindingCount,
       kClassMemberBindingSize},
      {database.modportBindings, database.modportBindingCount,
       kModportBindingSize},
      {database.mailboxElementBindings, database.mailboxElementBindingCount,
       kMailboxElementBindingSize},
      {database.boxTypeBindings, database.boxTypeBindingCount,
       kBoxTypeBindingSize},
      {database.valueElementBindings, database.valueElementBindingCount,
       kValueElementBindingSize},
      {database.eventBindings, database.eventBindingCount, kEventBindingSize},
      {database.eventArrayStorageBindings,
       database.eventArrayStorageBindingCount, kEventArrayStorageBindingSize},
      {database.threadOriginBindings, database.threadOriginBindingCount,
       kThreadOriginBindingSize},
      {database.callSiteBindings, database.callSiteBindingCount,
       kCallSiteBindingSize},
      {database.frameLocalBindings, database.frameLocalBindingCount,
       kFrameLocalBindingSize},
      {database.callDispatchBindings, database.callDispatchBindingCount,
       kCallDispatchBindingSize},
      {database.classDispatchMethodBindings,
       database.classDispatchMethodBindingCount,
       kClassDispatchMethodBindingSize},
      {database.classDispatchParentBindings,
       database.classDispatchParentBindingCount,
       kClassDispatchParentBindingSize},
      {database.interfaceCallables, database.interfaceCallableCount,
       kInterfaceCallableSize},
      {database.interfaceInstances, database.interfaceInstanceCount,
       kInterfaceInstanceSize},
      {database.interfaceCallableBindings,
       database.interfaceCallableBindingCount, kInterfaceCallableBindingSize},
      {database.interfaceCallBindings, database.interfaceCallBindingCount,
       kInterfaceCallBindingSize},
      {database.callableSignatureBindings,
       database.callableSignatureBindingCount, kCallableSignatureBindingSize},
      {database.codeUnitScopeBindings, database.codeUnitScopeBindingCount,
       kCodeUnitScopeBindingSize},
      {database.initializerBindings, database.initializerBindingCount,
       kInitializerBindingSize},
      {database.expressionRootBindings, database.expressionRootBindingCount,
       kExpressionRootBindingSize},
      {database.expressionTemplates, database.expressionTemplateCount,
       kExpressionTemplateSize},
      {database.expressionNodes, database.expressionNodeCount,
       kExpressionNodeSize},
      {database.expressionOperands, database.expressionOperandCount,
       kExpressionOperandSize},
      {database.expressionLeaves, database.expressionLeafCount,
       kExpressionLeafSize},
      {database.expressionBoundMembers, database.expressionBoundMemberCount,
       kExpressionBoundMemberSize},
      {database.expressionLeafShapes, database.expressionLeafShapeCount,
       kExpressionLeafShapeSize},
      {database.terminalDriverBindings, database.terminalDriverBindingCount,
       kTerminalDriverBindingSize},
      {database.expressionAttributes, database.expressionAttributeCount,
       kExpressionAttributeSize},
      {database.expressionAttributeReverse, database.expressionAttributeCount,
       sizeof(uint32_t)},

      {database.relationIndices, database.relationIndexCount,
       kRelationIndexSize},
      {database.relationIndexDimensions, database.relationIndexDimensionCount,
       kRelationIndexDimensionSize},
      {database.relationIndexKeys, database.relationIndexKeyCount,
       kRelationIndexKeySize},
      {database.relationIndexMembers, database.relationIndexMemberCount,
       kRelationIndexMemberSize},
      {database.fixedProperties, database.fixedPropertyCount,
       kFixedPropertySize},
      {database.resolvedNetRuns, database.resolvedNetRunCount,
       kResolvedNetRunSize},
      {database.netDelayRuns, database.netDelayRunCount, kNetDelayRunSize},
      {database.staticObjects, database.staticObjectCount, kStaticObjectSize},
      {database.definitions, database.definitionCount, kDefinitionSize},
      {database.definitionBindings, database.definitionBindingCount,
       kDefinitionBindingSize},
      {database.definitionMembers, database.definitionMemberCount,
       kDefinitionMemberSize},
      {database.definitionMemberRelations,
       database.definitionMemberRelationCount, kDefinitionMemberRelationSize},
      {database.definitionMemberRelationTargets,
       database.definitionMemberRelationTargetCount,
       kDefinitionMemberRelationTargetSize},
      {database.definitionSpecializations,
       database.definitionSpecializationCount, kDefinitionSpecializationSize},
      {database.definitionSpecializationBindings,
       database.definitionSpecializationBindingCount,
       kDefinitionSpecializationBindingSize},
      {database.definitionParameterValues,
       database.definitionParameterValueCount, kDefinitionParameterValueSize},
      {database.definitionMemberEndpoints,
       database.definitionMemberEndpointCount, kDefinitionMemberEndpointSize},
      {database.definitionMemberInstanceRelations,
       database.definitionMemberInstanceRelationCount,
       kDefinitionMemberInstanceRelationSize},
      {database.definitionMemberInstanceRelationTargets,
       database.definitionMemberInstanceRelationTargetCount,
       kDefinitionMemberInstanceRelationTargetSize},
      {database.definitionMemberInstanceRelationInverses,
       database.definitionMemberInstanceRelationInverseCount,
       kDefinitionMemberInstanceRelationInverseSize},
      {database.frozenValues, database.frozenValueCount, kFrozenValueSize},
      {database.frozenValueBindings, database.frozenValueBindingCount,
       kFrozenValueBindingSize},
      {database.frozenValuePayload, database.frozenValuePayloadSize, 1},
  };
  for (size_t left = 0; left != std::size(sections); ++left)
    for (size_t right = left + 1; right != std::size(sections); ++right)
      if (!rangesDisjoint(sections[left].offset, sections[left].count,
                          sections[left].stride, sections[right].offset,
                          sections[right].count, sections[right].stride))
        return false;
  return true;
}
