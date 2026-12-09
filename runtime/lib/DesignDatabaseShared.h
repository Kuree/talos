//===- DesignDatabaseShared.h - Shared database declarations ----*- C++ -*-===//
//
// DesignDatabase.cpp is split into topic files (DesignDatabase<Topic>.cpp);
// the types, constants and functions that more than one of them uses are
// declared here, in namespace talos::runtime::design (alias design). A topic
// file defines the functions it shares by their qualified name
// (design::name).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_DESIGNDATABASESHARED_H
#define TALOS_RUNTIME_LIB_DESIGNDATABASESHARED_H

#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "VPIDesignForce.h"
#include "VPIExpressionValue.h"
#include "VPITimingCheckAccess.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITemporalBounds.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/DescriptorMap.h"
#include "talos/Runtime/StableHash.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cfenv>
#include <cstddef>
#include <cstring>
#include <limits>
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace talos::runtime::design {

using DatabaseHeader = talos_rt_design_database_header_v1;

inline constexpr uint64_t kHeaderSize = TALOS_RT_DESIGN_DATABASE_HEADER_SIZE;
inline constexpr uint64_t kScopeSize = 64;
inline constexpr uint64_t kObjectSize = 96;
inline constexpr uint64_t kTypeSize = 80;
inline constexpr uint64_t kIndexSize = 24;
inline constexpr uint64_t kStatementSize = 40;
inline constexpr uint64_t kStaticObjectSize =
    talos::reflection::StaticObjectLayout.size;
inline constexpr uint64_t kStatementSiteSize = 16;
inline constexpr uint64_t kRelationSize =
    talos::reflection::RelationLayout.size;
inline constexpr uint64_t kSemanticTypeSize =
    talos::reflection::SemanticTypeLayout.size;
inline constexpr uint64_t kSemanticTypeEdgeSize =
    talos::reflection::SemanticTypeEdgeLayout.size;
inline constexpr uint64_t kSemanticRootBindingSize =
    talos::reflection::SemanticRootBindingLayout.size;
inline constexpr uint64_t kClassTypeBindingSize =
    talos::reflection::ClassTypeBindingLayout.size;
inline constexpr uint64_t kSemanticClassBindingSize =
    talos::reflection::SemanticClassBindingLayout.size;
inline constexpr uint64_t kClassMemberBindingSize =
    talos::reflection::ClassMemberBindingLayout.size;
inline constexpr uint64_t kThreadOriginBindingSize =
    talos::reflection::ThreadOriginBindingLayout.size;
inline constexpr uint64_t kCallSiteBindingSize =
    talos::reflection::CallSiteBindingLayout.size;
inline constexpr uint64_t kFrameLocalBindingSize =
    talos::reflection::FrameLocalBindingLayout.size;
inline constexpr uint64_t kCallDispatchBindingSize =
    talos::reflection::CallDispatchBindingLayout.size;
inline constexpr uint64_t kClassDispatchMethodBindingSize =
    talos::reflection::ClassDispatchMethodBindingLayout.size;
inline constexpr uint64_t kClassDispatchParentBindingSize =
    talos::reflection::ClassDispatchParentBindingLayout.size;
inline constexpr uint64_t kInterfaceCallableSize =
    talos::reflection::InterfaceCallableLayout.size;
inline constexpr uint64_t kInterfaceInstanceSize =
    talos::reflection::InterfaceInstanceLayout.size;
inline constexpr uint64_t kInterfaceCallableBindingSize =
    talos::reflection::InterfaceCallableBindingLayout.size;
inline constexpr uint64_t kInterfaceCallBindingSize =
    talos::reflection::InterfaceCallBindingLayout.size;
inline constexpr uint64_t kCallableSignatureBindingSize =
    talos::reflection::CallableSignatureBindingLayout.size;
inline constexpr uint64_t kCodeUnitScopeBindingSize =
    talos::reflection::CodeUnitScopeBindingLayout.size;
inline constexpr uint64_t kInitializerBindingSize =
    talos::reflection::InitializerBindingLayout.size;
inline constexpr uint64_t kExpressionRootBindingSize =
    talos::reflection::ExpressionRootBindingLayout.size;
inline constexpr uint64_t kExpressionTemplateSize =
    talos::reflection::ExpressionTemplateLayout.size;
inline constexpr uint64_t kExpressionNodeSize =
    talos::reflection::ExpressionNodeLayout.size;
inline constexpr uint64_t kExpressionOperandSize =
    talos::reflection::ExpressionOperandLayout.size;
inline constexpr uint64_t kExpressionLeafSize =
    talos::reflection::ExpressionLeafLayout.size;
inline constexpr uint64_t kExpressionBoundMemberSize =
    talos::reflection::ExpressionBoundMemberLayout.size;
inline constexpr uint64_t kExpressionLeafShapeSize =
    talos::reflection::ExpressionLeafShapeLayout.size;
inline constexpr uint64_t kExpressionAttributeSize =
    talos::reflection::ExpressionAttributeLayout.size;
inline constexpr uint64_t kTerminalDriverBindingSize =
    talos::reflection::TerminalDriverBindingLayout.size;

inline constexpr uint64_t kEventBindingSize =
    talos::reflection::EventBindingLayout.size;
inline constexpr uint64_t kEventArrayStorageBindingSize =
    talos::reflection::EventArrayStorageBindingLayout.size;
inline constexpr uint64_t kModportBindingSize =
    talos::reflection::ModportBindingLayout.size;
inline constexpr uint64_t kBoxTypeBindingSize =
    talos::reflection::BoxTypeBindingLayout.size;
inline constexpr uint64_t kValueElementBindingSize =
    talos::reflection::ValueElementBindingLayout.size;
inline constexpr uint64_t kMailboxElementBindingSize =
    talos::reflection::MailboxElementBindingLayout.size;
inline constexpr uint64_t kRelationIndexSize =
    talos::reflection::RelationIndexLayout.size;
inline constexpr uint64_t kRelationIndexDimensionSize =
    talos::reflection::RelationIndexDimensionLayout.size;
inline constexpr uint64_t kRelationIndexKeySize =
    talos::reflection::RelationIndexKeyLayout.size;
inline constexpr uint64_t kRelationIndexMemberSize =
    talos::reflection::RelationIndexMemberLayout.size;
inline constexpr uint64_t kFixedPropertySize =
    talos::reflection::FixedPropertyLayout.size;
inline constexpr uint64_t kFrozenValueSize =
    talos::reflection::FrozenValueLayout.size;
inline constexpr uint64_t kFrozenValueBindingSize =
    talos::reflection::FrozenValueBindingLayout.size;
inline constexpr uint64_t kResolvedNetRunSize =
    talos::reflection::ResolvedNetRunLayout.size;
inline constexpr uint64_t kNetDelayRunSize =
    talos::reflection::NetDelayRunLayout.size;
inline constexpr uint64_t kDefinitionSize =
    talos::reflection::DefinitionLayout.size;
inline constexpr uint64_t kDefinitionBindingSize =
    talos::reflection::DefinitionBindingLayout.size;
inline constexpr uint64_t kDefinitionMemberSize =
    talos::reflection::DefinitionMemberLayout.size;
inline constexpr uint64_t kDefinitionMemberRelationSize =
    talos::reflection::DefinitionMemberRelationLayout.size;
inline constexpr uint64_t kDefinitionMemberRelationTargetSize =
    talos::reflection::DefinitionMemberRelationTargetLayout.size;
inline constexpr uint64_t kDefinitionSpecializationSize =
    talos::reflection::DefinitionSpecializationLayout.size;
inline constexpr uint64_t kDefinitionSpecializationBindingSize =
    talos::reflection::DefinitionSpecializationBindingLayout.size;
inline constexpr uint64_t kDefinitionParameterValueSize =
    talos::reflection::DefinitionParameterValueLayout.size;
inline constexpr uint16_t kDefinitionParameterLocal = UINT16_C(1) << 8;
inline constexpr uint16_t kDefinitionParameterRange = UINT16_C(1) << 9;
inline constexpr uint16_t kDefinitionParameterDefaultUnavailable = UINT16_C(1)
                                                                   << 10;
inline constexpr uint16_t kDefinitionParameterOriginalDefault = UINT16_C(1)
                                                                << 11;
inline constexpr uint16_t kDefinitionAssignmentNamed = 1;
inline constexpr uint16_t kDefinitionAssignmentType = 2;
inline constexpr uint16_t kDefinitionAssignmentDefault = 4;

inline constexpr uint64_t kDefinitionMemberEndpointSize =
    talos::reflection::DefinitionMemberEndpointLayout.size;
inline constexpr uint64_t kDefinitionMemberInstanceRelationSize =
    talos::reflection::DefinitionMemberInstanceRelationLayout.size;
inline constexpr uint64_t kDefinitionMemberInstanceRelationTargetSize =
    talos::reflection::DefinitionMemberInstanceRelationTargetLayout.size;
inline constexpr uint64_t kDefinitionMemberInstanceRelationInverseSize =
    talos::reflection::DefinitionMemberInstanceRelationInverseLayout.size;

// Physical image offsets occupy the 00 prefix. The other prefixes provide
// allocation-free cursors and relation tokens for per-instance views of
// definition-owned declarations. The upper token payload names the compact
// instance-binding row, so member validation, parent recovery, and type lookup
// are constant time after the owning scope performs one binary search.
inline constexpr uint64_t kVirtualTagMask = UINT64_C(3) << 62;
inline constexpr uint64_t kVirtualMemberTag = UINT64_C(2) << 62;
inline constexpr uint64_t kVirtualForwardRelationTag = UINT64_C(1) << 62;
inline constexpr uint64_t kVirtualReverseRelationTag = UINT64_C(3) << 62;
inline constexpr uint64_t kVirtualScopeMask = (UINT64_C(1) << 30) - 1;
inline constexpr uint32_t kVirtualEndpointRelationFlag = UINT32_C(1) << 31;
inline constexpr uint32_t kVirtualRefObjectFlag = UINT32_C(1) << 31;
inline constexpr uint32_t kVirtualRefObjectRelationFlag = UINT32_C(1) << 30;
inline constexpr uint32_t kVirtualInstanceRelationTargetFlag = UINT32_C(1)
                                                               << 31;
inline constexpr uint16_t kVPIIODirectionRef = 6;

inline uint64_t virtualToken(uint64_t tag, uint32_t scope, uint32_t payload) {
  return tag | (uint64_t{scope} << 32) | payload;
}

inline bool decodeVirtualToken(uint64_t token, uint64_t tag, uint32_t &scope,
                               uint32_t &payload) {
  if ((token & kVirtualTagMask) != tag)
    return false;
  scope = static_cast<uint32_t>((token >> 32) & kVirtualScopeMask);
  payload = static_cast<uint32_t>(token);
  return true;
}

inline uint16_t read16(const uint8_t *data) {
  return uint16_t{data[0]} | (uint16_t{data[1]} << 8);
}

inline uint32_t compactStaticCapabilities(const uint8_t *record) {
  using namespace talos::reflection;
  uint32_t privateFlags =
      concurrentAssertionPropertyMask | assertionFormalDirectionMask;
  uint16_t kind = read16(record + 28);
  if (kind == uint16_t(VPIObjectKind::Tchk) ||
      kind == uint16_t(VPIObjectKind::TchkTerm))
    return 0;
  if (isVPIClockingObject(kind))
    privateFlags |= clockingEdgeMask;
  if (kind == uint16_t(VPIObjectKind::IODecl))
    privateFlags |= staticIODirectionMask;
  if (kind == uint16_t(VPIObjectKind::Attribute))
    privateFlags |= attributeOnDefinition;
  if (kind == uint16_t(VPIObjectKind::ModPath))
    privateFlags |= modulePathFlagMask;
  if (kind == uint16_t(VPIObjectKind::PathTerm))
    privateFlags |= pathTermFlagMask;
  return read16(record + 30) & ~privateFlags;
}

inline uint32_t read32(const uint8_t *data) {
  uint32_t value = 0;
  for (unsigned byte = 0; byte != 4; ++byte)
    value |= uint32_t{data[byte]} << (byte * 8);
  return value;
}

inline uint32_t recordKind(const uint8_t *record) {
  return static_cast<uint32_t>(
      talos::reflection::unpackRecordKind(read32(record)));
}

inline uint32_t recordVPIKind(const uint8_t *record) {
  return talos::reflection::unpackRecordKindPayload(read32(record));
}

inline uint64_t read64(const uint8_t *data) {
  uint64_t value = 0;
  for (unsigned byte = 0; byte != 8; ++byte)
    value |= uint64_t{data[byte]} << (byte * 8);
  return value;
}

inline int64_t readI64(const uint8_t *data) {
  return static_cast<int64_t>(read64(data));
}

uint64_t nameHash(const uint8_t *name, uint64_t size);

using Database = DesignDatabaseCache;

talos_rt_status designVPIRelationRange(const Database &database,
                                       talos_rt_design_cursor_v1 source,
                                       uint32_t selector, bool iterate,
                                       VPIRelationRange *outRange);

inline uint64_t semanticDirectoryBaseSize(uint32_t profile) {
  using namespace talos::reflection;
  return SemanticDirectoryLayout.size +
         ((profile & expressionAttributeProfile)
              ? ExpressionAttributeDirectoryLayout.size
              : 0);
}

struct CoverageScopeTable {
  const uint8_t *rows = nullptr;
  uint64_t count = 0;

  talos::reflection::CoverageScopeBindingView row(uint64_t index) const {
    return talos::reflection::CoverageScopeBindingView(
        rows + index * talos::reflection::CoverageScopeBindingLayout.size);
  }
};

// The optional extension needs no per-context storage. Its extent was checked
// by parseHeader, and the row identities are validated with the other tables.
inline CoverageScopeTable coverageScopeTable(const Database &database) {
  using namespace talos::reflection;
  if (!(database.profile & coverageScopeProfile))
    return {};
  const uint8_t *directory = database.data +
      HeaderView(database.data).getReserved() +
      semanticDirectoryBaseSize(database.profile);
  return {directory + CoverageScopeDirectoryLayout.size,
          CoverageScopeDirectoryView(directory).getCount()};
}

bool parseHeader(const talos_rt_execution_descriptor_v1 *execution,
                 Database &database);

inline bool isScopeOffset(const Database &database, uint64_t offset) {
  return offset >= database.scopes &&
         offset - database.scopes < database.scopeCount * kScopeSize &&
         (offset - database.scopes) % kScopeSize == 0;
}

inline bool isObjectOffset(const Database &database, uint64_t offset) {
  return offset >= database.objects &&
         offset - database.objects < database.objectCount * kObjectSize &&
         (offset - database.objects) % kObjectSize == 0;
}

inline bool isTypeOffset(const Database &database, uint64_t offset) {
  return offset >= database.types &&
         offset - database.types < database.typeCount * kTypeSize &&
         (offset - database.types) % kTypeSize == 0;
}

inline bool isStatementOffset(const Database &database, uint64_t offset) {
  return offset >= database.statements &&
         offset - database.statements <
             database.statementCount * kStatementSize &&
         (offset - database.statements) % kStatementSize == 0;
}

inline bool isStaticObjectOffset(const Database &database, uint64_t offset) {
  return offset >= database.staticObjects &&
         offset - database.staticObjects <
             database.staticObjectCount * kStaticObjectSize &&
         (offset - database.staticObjects) % kStaticObjectSize == 0;
}

bool relationSourceForCursor(const Database &database, uint64_t offset,
                             talos::reflection::TableKind &table,
                             uint32_t &index);

bool findDefinitionBinding(const Database &database, uint32_t scopeIndex,
                           uint32_t &definition, uint32_t &specialization,
                           uint32_t *bindingIndex = nullptr);

inline bool definitionAssignment(const uint8_t *member) {
  return read16(member + 16) ==
         uint32_t(talos::reflection::VPIObjectKind::ParamAssign);
}
inline uint32_t definitionSourceKind(const uint8_t *member) {
  using Kind = talos::reflection::VPIObjectKind;
  return definitionAssignment(member)
             ? uint32_t(read16(member + 18) & kDefinitionAssignmentType
                            ? Kind::TypeParameter
                            : Kind::Parameter)
             : read16(member + 16);
}
inline uint16_t definitionSourceSelector(const uint8_t *member) {
  using Rel = talos::reflection::VPIRelationKind;
  return uint16_t(definitionAssignment(member) ? Rel::RhsRel : Rel::ExprRel);
}

bool isDefinitionMemberInventory(
    const talos::reflection::VPITraversalDescriptor &edge);

uint32_t definitionEndpointCount(const Database &database,
                                 const uint8_t *definition,
                                 uint32_t limit = UINT32_MAX);

bool virtualMemberForCursor(const Database &database, uint64_t offset,
                            uint32_t &scopeIndex, uint32_t &memberIndex,
                            const uint8_t *&member,
                            uint32_t *outBindingIndex = nullptr,
                            uint32_t *outSpecialization = nullptr,
                            bool *outRefObject = nullptr);

bool findDefinitionMemberSemanticRoot(const Database &database,
                                      uint32_t specializationIndex,
                                      uint32_t memberIndex,
                                      uint32_t &semanticType,
                                      uint32_t *outBindingIndex = nullptr);

bool semanticBitWidth(const Database &database, uint32_t semanticType,
                      uint64_t &bitWidth);

talos_rt_status semanticPackedBitWidth(const Database &database, uint32_t index,
                                       uint64_t *outWidth);

bool packedObjectReferenceOffset(const Database &database, uint32_t packed,
                                 uint64_t &offset);

bool packedFrameLocalScopeOffset(const Database &database, uint32_t packed,
                                 uint64_t &offset);

inline bool packedObjectReferenceForCursor(const Database &database,
                                           uint64_t offset, uint32_t &packed) {
  talos::reflection::TableKind table;
  uint32_t index = 0;
  if (!relationSourceForCursor(database, offset, table, index) ||
      (table != talos::reflection::TableKind::Object &&
       table != talos::reflection::TableKind::StaticObject) ||
      !talos::reflection::tryPackTableIndex(table, index, packed) ||
      packed == UINT32_MAX)
    return false;
  return true;
}

inline uint32_t objectReferenceVPIKind(const Database &database,
                                       uint64_t offset) {
  if (isStaticObjectOffset(database, offset))
    return read16(database.data + offset + 28);
  return recordVPIKind(database.data + offset);
}

bool findSemanticRootBinding(const Database &database, uint32_t packedObject,
                             uint32_t &semanticType);

bool getString(const Database &database, uint64_t offset,
               std::string_view &out);

inline bool frozenValueAt(const Database &database, uint32_t valueIndex,
                          VPIFrozenValue &value) {
  if (valueIndex >= database.frozenValueCount)
    return false;
  const uint8_t *record = database.data + database.frozenValues +
                          uint64_t{valueIndex} * kFrozenValueSize;
  value.kindAndFlags = read32(record);
  value.bitWidth = read64(record + 8);
  value.payload =
      database.data + database.frozenValuePayload + read64(record + 16);
  value.payloadSize = read64(record + 24);
  value.literalSpelling = nullptr;
  value.literalSpellingSize = 0;
  if (talos::reflection::isVPIFloatingLiteral(value.kindAndFlags)) {
    std::string_view spelling;
    if (!getString(database, database.strings + read32(record + 4), spelling))
      return false;
    value.literalSpelling = spelling.data();
    value.literalSpellingSize = spelling.size();
  }
  return true;
}

bool findDefinitionParameterValue(const Database &database,
                                  uint32_t specialization, uint32_t member,
                                  VPIFrozenValue &value);

bool findFrozenValue(const Database &database, uint32_t packedObject,
                     VPIFrozenValue &value);

inline talos::reflection::RelationView relationAt(const Database &database,
                                                  uint64_t index) {
  return talos::reflection::RelationView(database.data + database.relations +
                                         index * kRelationSize);
}

uint64_t lowerBoundRelation(const Database &database,
                            talos::reflection::TableKind table,
                            uint32_t sourceIndex, uint16_t selector,
                            bool iterate);

uint64_t upperBoundRelation(const Database &database, uint64_t low,
                            talos::reflection::TableKind table,
                            uint32_t sourceIndex, uint16_t selector,
                            bool iterate);

inline bool relationMatches(const talos::reflection::RelationView &relation,
                            talos::reflection::TableKind table,
                            uint32_t sourceIndex, uint16_t selector,
                            bool iterate) {
  return talos::reflection::unpackRelationSourceTable(
             relation.getSourceKindAndTable()) == table &&
         relation.getSourceIndex() == sourceIndex &&
         relation.getSelector() == selector &&
         talos::reflection::relationSourceIsIterate(
             relation.getSourceKindAndTable()) == iterate;
}

bool getRecord(const Database &database, uint64_t offset,
               const uint8_t *&record, uint32_t &kind);

bool getString(const Database &database, uint64_t offset,
               std::string_view &result);

inline bool rangeExtent(const uint8_t *record, uint64_t &extent) {
  int64_t left = readI64(record + 16);
  int64_t right = readI64(record + 24);
  uint64_t distance =
      left >= right
          ? static_cast<uint64_t>(left) - static_cast<uint64_t>(right)
          : static_cast<uint64_t>(right) - static_cast<uint64_t>(left);
  if (distance == UINT64_MAX)
    return false;
  extent = distance + 1;
  return true;
}

inline uint64_t nextOffset(const uint8_t *record, uint32_t kind) {
  return read64(record + (kind == TALOS_RT_DESIGN_RECORD_SCOPE ? 32 : 24));
}

inline constexpr uint32_t kPortIdentityCaps =
    TALOS_RT_DESIGN_CAP_PORT_INPUT | TALOS_RT_DESIGN_CAP_PORT_OUTPUT |
    TALOS_RT_DESIGN_CAP_PORT_REF | TALOS_RT_DESIGN_CAP_PORT_ORDINAL_MASK;

bool findCallableSource(const Database &database, uint32_t codeUnitObjectIndex,
                        uint32_t &packedSource, uint64_t &sourceOffset);

bool findInitializerSource(const Database &database, uint64_t codeUnitID,
                           uint32_t &source);

inline constexpr uint32_t lexicalInheritanceFlags =
    TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC |
    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE |
    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS |
    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETERS |
    TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT |
    TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT |
    TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS;

inline constexpr uint32_t kExpressionCursorFlag = UINT32_C(1) << 30;
inline constexpr uint32_t kExpressionOperandLeafFlag = UINT32_C(1) << 31;
inline constexpr uint32_t kExpressionInstanceRelation = UINT32_MAX - 1;
inline constexpr uint32_t kExpressionModuleRelation = UINT32_MAX - 2;
inline constexpr uint32_t kExpressionUseOwnerRelation = UINT32_MAX - 3;
inline constexpr uint32_t kDefaultInstanceRelation = UINT32_MAX - 4;
inline constexpr uint32_t kDefaultModuleRelation = UINT32_MAX - 5;
// The low two bits encode the scope table. The token context is its index.
inline constexpr uint32_t kExpressionCallScopeRelation = UINT32_C(0xffffffe0);
// A root group iterates root indices in the low payload bits. This domain is
// disjoint from operand indices (<2^30) and the high reserved sentinels.
inline constexpr uint32_t kExpressionRootGroupFlag = UINT32_C(1) << 31;
inline constexpr uint32_t kExpressionPayloadDomainMask = UINT32_C(3) << 30;

inline const uint8_t *expressionRoot(const Database &database, uint32_t index) {
  return index < database.expressionRootBindingCount
             ? database.data + database.expressionRootBindings +
                   uint64_t{index} * kExpressionRootBindingSize
             : nullptr;
}
inline bool isConcreteTypeDefault(const uint8_t *root) {
  return (read16(root + 14) &
          talos::reflection::expressionRootConcreteTypeDefault) != 0;
}
inline const uint8_t *expressionTemplate(const Database &database,
                                         const uint8_t *root) {
  if (isConcreteTypeDefault(root))
    return nullptr;
  uint32_t index = read32(root + 4);
  return index < database.expressionTemplateCount
             ? database.data + database.expressionTemplates +
                   uint64_t{index} * kExpressionTemplateSize
             : nullptr;
}
inline const uint8_t *expressionNode(const Database &database,
                                     const uint8_t *recipe, uint32_t ordinal) {
  uint32_t first = read32(recipe + 4), count = read32(recipe + 8);
  return ordinal < count &&
                 uint64_t{first} + ordinal < database.expressionNodeCount
             ? database.data + database.expressionNodes +
                   (uint64_t{first} + ordinal) * kExpressionNodeSize
             : nullptr;
}

inline talos::reflection::ExpressionAttributeView
expressionAttributeAt(const Database &database, uint32_t index) {
  return talos::reflection::ExpressionAttributeView(
      database.data + database.expressionAttributes +
      uint64_t{index} * kExpressionAttributeSize);
}

inline bool isDefinitionDefault(const uint8_t *root) {
  return (read16(root + 14) &
          talos::reflection::expressionRootDefinitionMember) != 0;
}

bool expressionForCursor(const Database &database, uint64_t cursor,
                         uint32_t &rootIndex, uint32_t &ordinal,
                         const uint8_t *&root, const uint8_t *&recipe,
                         const uint8_t *&node,
                         uint32_t *outDefaultBinding = nullptr);
inline const uint8_t *expressionOperandShape(const Database &database,
                                             const uint8_t *recipe,
                                             uint32_t operand) {
  if (!(operand & kExpressionOperandLeafFlag))
    return nullptr;
  uint32_t index = operand & ~kExpressionOperandLeafFlag;
  if (index >= read32(recipe + 20))
    return nullptr;
  return database.data + database.expressionLeafShapes +
         (uint64_t{read32(recipe + 24)} + index) * kExpressionLeafShapeSize;
}

bool expressionContext(const Database &database, const uint8_t *root,
                       uint32_t &scope, uint32_t *outKind = nullptr,
                       uint64_t *outOwner = nullptr,
                       uint32_t defaultBinding = UINT32_MAX);

struct ExpressionLeafInfo {
  uint64_t cursor = 0;
  uint32_t kind = 0, semantic = 0;
};
bool lexicalCallScope(const Database &database, uint32_t packed,
                      uint64_t &scope, uint32_t &kind);

bool enclosingInstance(const Database &database, uint32_t scope,
                       bool requireModule, uint64_t &offset, uint32_t &kind);

uint64_t recordedScopeOffset(const Database &database,
                             talos::reflection::TableKind table,
                             const uint8_t *record);

bool generatedProcessScope(const Database &database, const uint8_t *process,
                           uint32_t packedScope, uint64_t scopeOffset);

bool effectiveStatementScope(const Database &database, uint32_t sourceIndex,
                             talos::reflection::TableKind &targetTable,
                             uint32_t &targetIndex);

bool physicalAssertionInstance(const Database &database,
                               talos::reflection::TableKind table,
                               const uint8_t *source, uint32_t kind,
                               uint64_t &offset, uint32_t &instanceKind);

bool expressionLeaf(const Database &database, const uint8_t *root,
                    uint32_t ordinal, ExpressionLeafInfo &out,
                    uint32_t defaultBinding = UINT32_MAX);

bool expressionFrozen(const Database &database, uint32_t index,
                      VPIFrozenValue &out);

inline bool isClockingReferenceNode(const uint8_t *node) {
  return talos::reflection::isVPIClockingReference(read16(node));
}

bool isZeroReplicationNode(const uint8_t *node);

bool expressionOperandIsConstant(const Database &database, const uint8_t *root,
                                 const uint8_t *recipe, uint32_t operand,
                                 bool authoredDelay = false);

bool validateDatabaseImpl(const Database &database);

// Reflection entry points have a C ABI. Keep allocator failures and malformed
// graph corner cases from unwinding through callers that cannot catch C++
// exceptions; design_validate retains its explicit outer guard as well.
inline talos_rt_status validateDatabase(const Database &database) noexcept {
  TALOS_RT_TRY {
    return validateDatabaseImpl(database) ? TALOS_RT_OK
                                          : TALOS_RT_INVALID_DESIGN;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

inline uint64_t nameHash(const uint8_t *name, uint64_t size) {
  return talos_stable_hash(name, size);
}

inline bool
matchesExecution(const Database &database,
                 const talos_rt_execution_descriptor_v1 *execution) noexcept {
  return execution && database.validated &&
         database.data == execution->design_database &&
         database.size == execution->design_database_size &&
         database.stateBitCount == execution->state_bit_count;
}

talos_rt_status
loadValidatedDatabase(const talos_rt_execution_descriptor_v1 *execution,
                      Database &database) noexcept;

inline const Database *cachedDatabase(const talos_rt_context *context) {
  if (!context ||
      !matchesExecution(context->designDatabase, context->execution))
    return nullptr;
  return &context->designDatabase;
}

talos_rt_status designParent(const Database &database,
                             talos_rt_design_cursor_v1 cursor,
                             talos_rt_design_cursor_v1 *outCursor);

talos_rt_status designVPIType(const Database &database,
                              talos_rt_design_cursor_v1 cursor,
                              uint32_t *outType);

talos_rt_status designVPIFixedProperty(const Database &database,
                                       talos_rt_design_cursor_v1 cursor,
                                       uint32_t selector,
                                       VPIFixedPropertyValue *outValue);

} // namespace talos::runtime::design

namespace design = talos::runtime::design;

#endif // TALOS_RUNTIME_LIB_DESIGNDATABASESHARED_H
