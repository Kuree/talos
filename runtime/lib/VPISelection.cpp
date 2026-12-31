//===- VPISelection.cpp - Indexed selections and snapshots ----------------===//
//
// Indexed selections of arrays, containers and aggregates, plus class
// references, mailbox/message snapshots and virtual interface/clocking reads.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "VPIHandleToken.h"

#include <cctype>
#include <cstring>

using namespace talos::runtime::vpi;

bool vpi::isVariableVPIKind(uint32_t type) {
  const auto *descriptor = talos::reflection::findVPIObjectKind(type);
  return descriptor && (descriptor->families &
                        talos::reflection::vpiFamilyMask(
                            talos::reflection::VPIObjectFamily::Variable)) != 0;
}

bool vpi::semanticTypeInfo(__vpiHandle *handle,
                           talos_rt_design_cursor_v1 cursor,
                           talos_rt_design_semantic_type_info_v1 &info) {
  if (talos_rt_cached_design_semantic_type_info(handle->owner->context, cursor,
                                                &info) == TALOS_RT_OK) {
    if (handle->suppressSemanticDimension &&
        cursor.offset == handle->semanticCursor.offset)
      projectScalarBitTypespec(info);
    return true;
  }
  setError(handle->owner, "VPI semantic type metadata lookup failed",
           vpiInternal);
  return false;
}

bool vpi::semanticEdge(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                       uint32_t ordinal,
                       talos_rt_design_semantic_type_edge_v1 &edge) {
  if (talos_rt_cached_design_semantic_type_edge(handle->owner->context, cursor,
                                                ordinal, &edge) == TALOS_RT_OK)
    return true;
  setError(handle->owner, "VPI semantic type edge lookup failed", vpiInternal);
  return false;
}

bool vpi::semanticElement(__vpiHandle *handle, talos_rt_design_cursor_v1 cursor,
                          talos_rt_design_cursor_v1 &element) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, cursor, info))
    return false;
  for (uint32_t ordinal = 0; ordinal != info.edge_count; ++ordinal) {
    talos_rt_design_semantic_type_edge_v1 edge{};
    if (!semanticEdge(handle, cursor, ordinal, edge))
      return false;
    if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT) {
      element = edge.child;
      return true;
    }
  }
  return false;
}

bool vpi::unpackedArrayElementCount(__vpiHandle *handle,
                                    talos_rt_design_cursor_v1 cursor,
                                    uint64_t &count) {
  count = 1;
  for (;;) {
    talos_rt_design_type_info_v1 type{};
    if (cursor.offset == 0 ||
        talos_rt_cached_design_type_info(handle->owner->context, cursor,
                                         &type) != TALOS_RT_OK)
      return false;
    if (type.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
        (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
      return true;
    uint64_t ordinal = 0, extent = 0;
    if (!sourceIndexOrdinal(type.range_left, type.range_right, type.range_left,
                            ordinal, extent) ||
        extent > UINT64_MAX / count)
      return false;
    count *= extent;
    cursor = type.element_type;
  }
}

bool vpi::physicalTypeInfo(__vpiHandle *handle,
                           talos_rt_design_type_info_v1 &type) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  if (info.type_offset == 0 ||
      talos_rt_cached_design_type_info(
          handle->owner->context, {info.type_offset}, &type) != TALOS_RT_OK) {
    setError(handle->owner, "design type metadata lookup failed", vpiInternal);
    return false;
  }
  return true;
}

bool vpi::physicalUnpackedArrayDimensions(__vpiHandle *handle,
                                          uint32_t &dimensions) {
  talos_rt_design_info_v1 info{};
  if (!infoFor(handle, info))
    return false;
  dimensions = 0;
  talos_rt_design_cursor_v1 cursor{info.type_offset};
  for (;;) {
    talos_rt_design_type_info_v1 type{};
    if (cursor.offset == 0 ||
        talos_rt_cached_design_type_info(handle->owner->context, cursor,
                                         &type) != TALOS_RT_OK) {
      setError(handle->owner, "design type metadata lookup failed",
               vpiInternal);
      return false;
    }
    if (type.kind != TALOS_RT_DESIGN_TYPE_ARRAY ||
        (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0)
      return true;
    if (dimensions == UINT32_MAX) {
      setError(handle->owner, "physical array dimension count exceeds ABI",
               vpiInternal);
      return false;
    }
    ++dimensions;
    cursor = type.element_type;
  }
}

namespace {

bool supportsPackedBitSelect(__vpiHandle *handle,
                             talos_rt_design_cursor_v1 semantic,
                             uint32_t exactType) {
  if (semantic.offset == 0) {
    switch (exactType) {
    case vpiByteVar:
    case vpiShortIntVar:
    case vpiIntVar:
    case vpiLongIntVar:
    case vpiIntegerVar:
    case vpiTimeVar:
    case vpiBitVar:
    case vpiReg:
    case vpiStructVar:
    case vpiUnionVar:
    case vpiEnumVar:
    case vpiPackedArrayVar:
    case vpiNet:
    case vpiByteNet:
    case vpiShortIntNet:
    case vpiIntNet:
    case vpiLongIntNet:
    case vpiIntegerNet:
    case vpiTimeNet:
    case vpiBitNet:
    case vpiStructNet:
    case vpiUnionNet:
    case vpiEnumNet:
    case vpiPackedArrayNet:
    case vpiInterconnectNet:
    case vpiPort:
      return true;
    default:
      return false;
    }
  }
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, semantic, info))
    return false;
  switch (info.kind) {
  case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
  case TALOS_RT_DESIGN_SEMANTIC_BIT:
  case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
  case TALOS_RT_DESIGN_SEMANTIC_REG:
  case TALOS_RT_DESIGN_SEMANTIC_BYTE:
  case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INT:
  case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
  case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
  case TALOS_RT_DESIGN_SEMANTIC_ENUM:
  case TALOS_RT_DESIGN_SEMANTIC_TIME:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION:
  case TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY:
    return true;
  default:
    return false;
  }
}

} // namespace

bool vpi::isIndexedArrayMember(const __vpiHandle *handle) {
  if (handle->form == VPIObjectForm::SnapshotValue)
    return !handle->snapshot->indexExpression && handle->snapshot->parent &&
           handle->snapshot->parent->array &&
           handle->snapshot->parent->exactType == vpiRegArray;
  if (handle->form == VPIObjectForm::Indexed)
    return !handle->selectionSteps.empty() &&
           handle->selectionSteps.back().arrayDimension &&
           !handle->selectionSteps.back().packed;
  if (handle->form != VPIObjectForm::Design)
    return false;
  VPIArrayMemberInfo member{};
  return talos_rt_cached_vpi_array_member(
             handle->owner->context, handle->cursor, &member) == TALOS_RT_OK;
}

bool vpi::isIndexedPackedArrayMember(const __vpiHandle *handle,
                                     uint32_t objectType) {
  if (handle->form == VPIObjectForm::SnapshotValue)
    return handle->snapshot->parent && handle->snapshot->parent->array &&
           handle->snapshot->parent->exactType == vpiPackedArrayVar;
  if (handle->form != VPIObjectForm::Indexed ||
      handle->selectionSteps.empty() ||
      !handle->selectionSteps.back().arrayDimension ||
      !handle->selectionSteps.back().packed)
    return false;
  switch (objectType) {
  case vpiEnumNet:
  case vpiStructNet:
  case vpiUnionNet:
  case vpiPackedArrayNet:
  case vpiStructVar:
  case vpiUnionVar:
  case vpiEnumVar:
  case vpiPackedArrayVar:
    return true;
  default:
    return false;
  }
}

bool vpi::supportsIndexQuery(const __vpiHandle *handle, uint32_t objectType) {
  return objectType == vpiNetBit || objectType == vpiRegBit ||
         isIndexedArrayMember(handle) ||
         isIndexedPackedArrayMember(handle, objectType);
}

bool vpi::staticArrayMemberIndexSteps(__vpiHandle *handle,
                                      std::vector<VPISelectionStep> &steps) {
  if (!handle || handle->form != VPIObjectForm::Design)
    return false;
  TALOS_RT_TRY {
    steps.clear();
    talos_rt_design_cursor_v1 cursor = handle->cursor;
    bool foundMember = false;
    while (true) {
      VPIArrayMemberInfo member{};
      talos_rt_status status = talos_rt_cached_vpi_array_member(
          handle->owner->context, cursor, &member);
      if (status == TALOS_RT_EOF)
        return foundMember;
      if (status != TALOS_RT_OK || member.array.offset == cursor.offset)
        return false;
      foundMember = true;
      std::vector<VPISelectionStep> dimensions(member.index.dimensionCount);
      if (member.index.sparse) {
        int64_t index = 0;
        if (dimensions.size() != 1 ||
            talos_rt_cached_vpi_relation_index_ordinal_key(
                handle->owner->context, member.index, member.ordinal, &index) !=
                TALOS_RT_OK)
          return false;
        dimensions[0].index = index;
        dimensions[0].selectionOrdinal = 0;
        dimensions[0].arrayDimension = true;
      } else {
        uint64_t flattened = member.ordinal;
        for (size_t dimension = member.index.dimensionCount; dimension != 0;) {
          --dimension;
          int64_t left = 0, right = 0;
          if (talos_rt_cached_vpi_relation_index_dimension(
                  handle->owner->context, member.index,
                  static_cast<uint32_t>(dimension), &left,
                  &right) != TALOS_RT_OK)
            return false;
          uint64_t ordinal = 0, extent = 0;
          if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
              extent == 0)
            return false;
          uint64_t coordinate = flattened % extent;
          flattened /= extent;
          dimensions[dimension].index =
              left >= right ? left - static_cast<int64_t>(coordinate)
                            : left + static_cast<int64_t>(coordinate);
          dimensions[dimension].selectionOrdinal =
              static_cast<uint32_t>(dimension);
          dimensions[dimension].arrayDimension = true;
        }
        if (flattened != 0)
          return false;
      }
      steps.insert(steps.begin(), dimensions.begin(), dimensions.end());
      cursor = member.array;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not allocate VPI member indices", vpiSystem);
    return false;
  }
}

namespace {

uint32_t
indexedResultType(__vpiHandle *source,
                  const talos::reflection::VPIIndexedAccessDescriptor &access,
                  talos_rt_design_cursor_v1 semanticType,
                  bool selectedPhysicalUnpackedArray, bool terminalBit) {
  if (terminalBit)
    return access.terminalResult;
  if (selectedPhysicalUnpackedArray)
    return access.unpackedFallback;
  if (access.mapSemanticType && semanticType.offset != 0) {
    uint32_t publicTypespec = semanticTypespecKind(source->owner, semanticType);
    if (const auto *mapping = talos::reflection::findVPIIndexedTypeResult(
            access.accessKind, publicTypespec))
      return mapping->resultType;
    // The object model has no typespec for a covergroup (IEEE 1800-2023 37.25).
    talos_rt_design_semantic_type_info_v1 info{};
    if (semanticTypeInfo(source, semanticType, info) &&
        info.kind == TALOS_RT_DESIGN_SEMANTIC_COVERGROUP)
      return vpiClassVar;
  }
  return access.packedFallback;
}

} // namespace

vpiHandle
vpi::makeIndexedHandle(__vpiHandle *source, uint32_t rootType,
                       talos::reflection::VPIIndexedAccessKind accessKind,
                       std::vector<VPISelectionStep> steps) {
  if (!source || steps.empty())
    return nullptr;
  talos_rt_design_info_v1 info{};
  if (!indexedInfoForSteps(source, steps, info)) {
    setError(source->owner, "indexed VPI metadata lookup failed", vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Indexed;
    handle->cursor = source->cursor;
    handle->semanticCursor = steps.back().semanticType;
    handle->exactVpiType = steps.back().exactVpiType;
    handle->statement = source->statement;
    handle->protectedObject = source->protectedObject;
    handle->allocationScheme = source->allocationScheme;
    handle->classDefinitionOrigin = source->classDefinitionOrigin;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->suppressSemanticDimension = steps.back().suppressSemanticDimension;
    handle->selectionRootType = rootType;
    handle->selectionAccessKind = accessKind;
    handle->selectionBitOffset = steps.back().bitOffset;
    handle->selectionSteps = std::move(steps);
    handle->hasInfo = true;
    handle->info = info;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle
vpi::makeInterfaceSelectionHandle(__vpiHandle *source, uint32_t rootType,
                                  const std::vector<VPISelectionStep> &steps) {
  if (!source)
    return nullptr;
  TALOS_RT_TRY {
    return makeIndexedHandle(
        source, rootType,
        talos::reflection::VPIIndexedAccessKind::VariableElement, steps);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate virtual-interface selection",
             vpiSystem);
    return nullptr;
  }
}

VPIInterModPathEndpoint vpi::interModPathEndpointFor(const __vpiHandle &port) {
  VPIInterModPathEndpoint endpoint;
  endpoint.form = port.form;
  endpoint.cursor = port.cursor;
  endpoint.exactVpiType =
      static_cast<uint32_t>(vpiTypeForHandle(const_cast<__vpiHandle *>(&port)));
  endpoint.selectionRootType = port.selectionRootType;
  endpoint.selectionAccessKind = port.selectionAccessKind;
  endpoint.selectionBitOffset = port.selectionBitOffset;
  endpoint.allocationScheme = port.allocationScheme;
  endpoint.selectionSteps = port.selectionSteps;
  return endpoint;
}

bool vpi::sameInterModPathEndpoint(const VPIInterModPathEndpoint &first,
                                   const VPIInterModPathEndpoint &second) {
  if (first.form != second.form ||
      first.cursor.offset != second.cursor.offset ||
      first.exactVpiType != second.exactVpiType ||
      first.selectionRootType != second.selectionRootType ||
      first.selectionAccessKind != second.selectionAccessKind ||
      first.selectionBitOffset != second.selectionBitOffset ||
      first.selectionSteps.size() != second.selectionSteps.size())
    return false;
  return std::equal(
      first.selectionSteps.begin(), first.selectionSteps.end(),
      second.selectionSteps.begin(),
      [](const VPISelectionStep &a, const VPISelectionStep &b) {
        return a.physicalType.offset == b.physicalType.offset &&
               a.semanticType.offset == b.semanticType.offset &&
               a.bitOffset == b.bitOffset && a.bitWidth == b.bitWidth &&
               a.index == b.index && a.selectionOrdinal == b.selectionOrdinal &&
               a.exactVpiType == b.exactVpiType && a.packed == b.packed &&
               a.arrayDimension == b.arrayDimension &&
               a.memberSemanticParent.offset == b.memberSemanticParent.offset &&
               a.memberSelection == b.memberSelection &&
               a.aggregateBoundary == b.aggregateBoundary &&
               a.suppressSemanticDimension == b.suppressSemanticDimension &&
               a.managedContainer == b.managedContainer &&
               sameAssociativeSelection(a.associativeKey, b.associativeKey);
      });
}

vpiHandle
vpi::makeInterModPathEndpointHandle(VPIState *state,
                                    const VPIInterModPathEndpoint &endpoint) {
  if (endpoint.form == VPIObjectForm::Design)
    return makeHandle(state, endpoint.cursor, endpoint.exactVpiType);
  if (endpoint.form != VPIObjectForm::Indexed ||
      endpoint.selectionSteps.empty())
    return nullptr;
  TALOS_RT_TRY {
    __vpiHandle source;
    source.owner = state;
    source.cursor = endpoint.cursor;
    source.form = endpoint.form;
    source.exactVpiType = endpoint.exactVpiType;
    source.selectionRootType = endpoint.selectionRootType;
    source.selectionAccessKind = endpoint.selectionAccessKind;
    source.selectionBitOffset = endpoint.selectionBitOffset;
    source.allocationScheme = endpoint.allocationScheme;
    return makeIndexedHandle(&source, endpoint.selectionRootType,
                             endpoint.selectionAccessKind,
                             endpoint.selectionSteps);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not copy VPI intermodule-path endpoint", vpiSystem);
    return nullptr;
  }
}

namespace {

vpiHandle makeRelationIndexedHandle(__vpiHandle *source, uint32_t rootType,
                                    std::vector<VPISelectionStep> steps,
                                    uint64_t remainingElements,
                                    int64_t nextLeft, int64_t nextRight);

} // namespace

vpiHandle vpi::makeIndexedPrefix(__vpiHandle *source, size_t count) {
  if (!source || source->form != VPIObjectForm::Indexed ||
      count > source->selectionSteps.size())
    return nullptr;
  if (count == 0) {
    vpiHandle result = makeRelatedHandle(
        source, source->cursor, source->selectionRootType, source->statement);
    if (result && source->localDeclarationID) {
      auto *handle = findHandle(result);
      if (!handle)
        return nullptr;
      handle->frameActivation = source->frameActivation;
      handle->localDeclarationID = source->localDeclarationID;
      handle->allocationScheme = source->allocationScheme;
    }
    return result;
  }
  TALOS_RT_TRY {
    std::vector<VPISelectionStep> prefix(
        source->selectionSteps.begin(), source->selectionSteps.begin() + count);
    if (source->selectionAccessKind ==
            talos::reflection::VPIIndexedAccessKind::RelationElement &&
        !isStoredClassEventArray(source)) {
      VPIRelationIndexInfo index{};
      if (talos_rt_cached_vpi_relation_index(
              source->owner->context, source->cursor, &index) != TALOS_RT_OK ||
          index.sparse || count >= index.dimensionCount)
        return nullptr;
      uint64_t remaining = 1;
      int64_t nextLeft = 0, nextRight = 0;
      for (uint32_t dimension = static_cast<uint32_t>(count);
           dimension != index.dimensionCount; ++dimension) {
        int64_t left = 0, right = 0;
        if (talos_rt_cached_vpi_relation_index_dimension(
                source->owner->context, index, dimension, &left, &right) !=
            TALOS_RT_OK)
          return nullptr;
        uint64_t ordinal = 0, extent = 0;
        if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
            remaining > UINT32_MAX / extent)
          return nullptr;
        if (dimension == count) {
          nextLeft = left;
          nextRight = right;
        }
        remaining *= extent;
      }
      return makeRelationIndexedHandle(source, source->selectionRootType,
                                       std::move(prefix), remaining, nextLeft,
                                       nextRight);
    }
    return makeIndexedHandle(source, source->selectionRootType,
                             source->selectionAccessKind, std::move(prefix));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI prefix", vpiSystem);
    return nullptr;
  }
}

// Their elements live in that container, which VPI does not reach yet.
void vpi::noticeManagedElementsUnavailable(VPIState *state) {
  setError(state,
           "elements of a dynamic array, queue or associative array are not "
           "available through VPI",
           vpiNotice);
}

// Whether a fixed unpacked array has a dynamic, queue or associative dimension
// below its own, as int fa[2][] does. Physical layout stops at that
// dimension's managed reference, so only the semantic type shows it.
bool vpi::hasManagedArrayDimensionBelow(__vpiHandle *handle,
                                        talos_rt_design_cursor_v1 semantic) {
  talos_rt_design_semantic_type_info_v1 type{};
  if (!semanticTypeInfo(handle, semantic, type))
    return false;
  while (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    talos_rt_design_cursor_v1 child{};
    if (!semanticElement(handle, semantic, child) ||
        !semanticTypeInfo(handle, child, type))
      return false;
    if (isManagedArrayKind(type.kind))
      return true;
    semantic = child;
  }
  return false;
}

bool vpi::isVirtualInterfaceSequence(__vpiHandle *source,
                                     talos_rt_design_cursor_v1 semantic) {
  for (;;) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(source, semantic, info))
      return false;
    if (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE)
      return true;
    if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE &&
        info.kind != TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
      return false;
    if (!semanticElement(source, semantic, semantic))
      return false;
  }
}

bool vpi::sequentialContainerElement(__vpiHandle *source,
                                     talos_rt_design_cursor_v1 semantic,
                                     uint64_t word,
                                     std::optional<uint64_t> index,
                                     VPIContainerElementSnapshot &snapshot) {
  snapshot = {};
  talos_rt_design_semantic_type_info_v1 parent{};
  talos_rt_design_cursor_v1 childSemantic{};
  if (!semanticTypeInfo(source, semantic, parent) ||
      !semanticElement(source, semantic, childSemantic))
    return false;
  if (parent.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
      parent.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE)
    return false;
  if (!word)
    return !index;
  auto *object =
      reinterpret_cast<talos_rt_object_v1 *>(static_cast<uintptr_t>(word));
  if (static_cast<uint64_t>(reinterpret_cast<uintptr_t>(object)) != word ||
      !talos_rt_managed_object_belongs_to(source->owner->context, object)) {
    setError(source->owner, "invalid array container reference", vpiNotice);
    return false;
  }
  const auto status =
      talos_rt_container_element_snapshot(object, index, &snapshot);
  if (status != TALOS_RT_OK) {
    if (status != TALOS_RT_EOF)
      setError(source->owner, "could not inspect array container",
               status == TALOS_RT_OUT_OF_MEMORY ||
                       status == TALOS_RT_OUT_OF_RESOURCES
                   ? vpiSystem
                   : vpiNotice);
    return false;
  }
  const uint32_t expectedContainer =
      parent.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY
          ? TALOS_RT_CONTAINER_DYNAMIC_ARRAY
          : TALOS_RT_CONTAINER_QUEUE;
  VPIValueLayoutOwner layout;
  auto match = talos_rt_cached_vpi_value_layout_owner(source->owner->context,
                                                      source->cursor, &layout);
  if (match == TALOS_RT_OK)
    match = talos_rt_vpi_element_matches(source->owner->context, layout,
                                         childSemantic, snapshot.element);
  if (snapshot.kind != expectedContainer || match != TALOS_RT_OK) {
    setError(
        source->owner, "array container does not match its declared layout",
        match == TALOS_RT_OUT_OF_MEMORY || match == TALOS_RT_OUT_OF_RESOURCES
            ? vpiSystem
            : vpiNotice);
    return false;
  }
  return true;
}

namespace {

bool snapshotIndexEquals(const VPISnapshotValue &key, PLI_INT32 index);
bool messageElementDescriptor(__vpiHandle *source,
                              std::optional<VPIValueLayoutOwner> layoutOwner,
                              talos_rt_design_cursor_v1 semantic,
                              talos_rt_element_type_v1 &element);
std::shared_ptr<const VPISnapshotValue>
snapshotMessageValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     std::optional<VPIValueLayoutOwner> layoutOwner,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes);

bool interfaceAssociativeSnapshot(__vpiHandle *source,
                                  talos_rt_design_cursor_v1 semantic,
                                  uint64_t word, VPIAssocSnapshot &snapshot,
                                  VPIValueLayoutOwner &layout,
                                  talos_rt_design_cursor_v1 &keySemantic,
                                  talos_rt_element_type_v1 &keyElement) {
  snapshot = {};
  talos_rt_design_semantic_type_edge_v1 keyEdge{};
  talos_rt_design_semantic_type_info_v1 keyInfo{};
  talos_rt_design_cursor_v1 element{};
  if (!semanticEdge(source, semantic, 0, keyEdge) ||
      keyEdge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX ||
      !semanticTypeInfo(source, keyEdge.child, keyInfo) ||
      !semanticElement(source, semantic, element) ||
      talos_rt_cached_vpi_value_layout_owner(
          source->owner->context, source->cursor, &layout) != TALOS_RT_OK) {
    setError(source->owner,
             "associative virtual-interface layout is unavailable", vpiNotice);
    return false;
  }
  keySemantic = keyEdge.child;
  if (!word)
    return true;
  auto *object = talos_rt_object_from_managed_word(word);
  if (word != talos_rt_managed_word_from_object(object) ||
      !talos_rt_managed_object_belongs_to(source->owner->context, object)) {
    setError(source->owner, "invalid associative virtual-interface reference",
             vpiNotice);
    return false;
  }
  auto status = talos_rt_assoc_snapshot(object, &snapshot);
  if (status == TALOS_RT_OK)
    status = talos_rt_vpi_element_matches(source->owner->context, layout,
                                          element, snapshot.element);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "associative virtual-interface storage mismatch",
             status == TALOS_RT_OUT_OF_MEMORY ||
                     status == TALOS_RT_OUT_OF_RESOURCES
                 ? vpiSystem
                 : vpiNotice);
    return false;
  }
  if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
    if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED)
      return true;
  } else if (messageElementDescriptor(source, layout, keySemantic,
                                      keyElement)) {
    switch (snapshot.keyKind) {
    case TALOS_RT_ASSOC_KEY_SIGNED:
    case TALOS_RT_ASSOC_KEY_UNSIGNED:
      if ((keyElement.kind == TALOS_RT_ELEMENT_BITS ||
           keyElement.kind == TALOS_RT_ELEMENT_LOGIC) &&
          keyElement.bit_width == snapshot.keyWidth &&
          ((keyInfo.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) ==
              (snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED))
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_STRING:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_STRING)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_CLASS:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_PROCESS:
      if (keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS)
        return true;
      break;
    case TALOS_RT_ASSOC_KEY_ELEMENT:
      if (snapshot.keyElement) {
        const auto match = talos_rt_vpi_element_matches(
            source->owner->context, layout, keySemantic, snapshot.keyElement);
        if (match == TALOS_RT_OK)
          return true;
        if (match == TALOS_RT_OUT_OF_MEMORY ||
            match == TALOS_RT_OUT_OF_RESOURCES) {
          setError(source->owner, "could not validate associative index layout",
                   vpiSystem);
          return false;
        }
      }
      break;
    }
  }
  if (!source->owner->errorLevel)
    setError(source->owner,
             "associative index does not match its declared type", vpiNotice);
  return false;
}

bool interfaceAssociativeKeys(
    __vpiHandle *source, const std::vector<VPISelectionStep> &steps,
    talos_rt_design_cursor_v1 semantic,
    std::vector<std::shared_ptr<const VPIAssociativeSelection>> &keys) {
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return false;
  TALOS_RT_TRY {
    uint64_t word = 0;
    VPIAssocSnapshot snapshot;
    VPIValueLayoutOwner layout;
    talos_rt_design_cursor_v1 keySemantic{};
    talos_rt_element_type_v1 keyElement{};
    if (!readManagedSelectionWord(source, steps, word) ||
        !interfaceAssociativeSnapshot(source, semantic, word, snapshot, layout,
                                      keySemantic, keyElement))
      return false;
    for (auto &entry : snapshot.entries) {
      auto key = std::make_shared<VPIAssociativeSelection>();
      key->kind = snapshot.keyKind;
      key->width = entry.keyWidth;
      key->identity = std::move(entry.identity);
      if (snapshot.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD) {
        if (!entry.keyWidth || entry.keyWidth > SIZE_MAX - 63 ||
            entry.key.size() != (entry.keyWidth + 7) / 8)
          return false;
        auto expression = std::make_shared<VPISnapshotValue>();
        expression->integral = expression->unsignedIndex = true;
        expression->indexExpression = true;
        expression->constType = vpiBinaryConst;
        expression->bitWidth = entry.keyWidth;
        expression->value.assign((entry.keyWidth + 63) / 64, 0);
        expression->unknown.assign(expression->value.size(), 0);
        for (size_t byte = 0; byte != entry.key.size(); ++byte)
          expression->value[byte / 8] |= uint64_t{entry.key[byte]}
                                         << ((byte % 8) * 8);
        key->expression = std::move(expression);
      } else {
        const uint64_t planes =
            (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
        const bool integral = snapshot.keyKind == TALOS_RT_ASSOC_KEY_SIGNED ||
                              snapshot.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED;
        if (!keyElement.value_size ||
            keyElement.value_size > SIZE_MAX / planes ||
            entry.key.size() != keyElement.value_size * (integral ? 1 : planes))
          return false;
        entry.key.resize(keyElement.value_size * planes, 0);
        key->expression =
            snapshotMessageValue(source, managed.getLane(), layout, keySemantic,
                                 keyElement, entry.key.data());
        if (!key->expression)
          return false;
      }
      keys.push_back(std::move(key));
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner,
             "could not copy associative virtual-interface indices", vpiSystem);
    return false;
  }
}

} // namespace

bool vpi::readInterfaceAssociativeElement(
    __vpiHandle *source, talos_rt_design_cursor_v1 semantic, uint64_t word,
    const VPIAssociativeSelection &key, std::vector<uint8_t> &value,
    const talos_rt_element_type_v1 **element) {
  VPIAssocSnapshot snapshot;
  VPIValueLayoutOwner layout;
  talos_rt_design_cursor_v1 keySemantic{};
  talos_rt_element_type_v1 keyElement{};
  if (!interfaceAssociativeSnapshot(source, semantic, word, snapshot, layout,
                                    keySemantic, keyElement))
    return false;
  if (snapshot.keyKind != key.kind)
    return false;
  for (auto &entry : snapshot.entries)
    if (entry.keyWidth == key.width && entry.identity == key.identity) {
      value = std::move(entry.value);
      if (element)
        *element = snapshot.element;
      return true;
    }
  return false;
}

namespace {

bool appendInterfaceAssociativeSelection(
    __vpiHandle *source, talos_rt_design_cursor_v1 semantic,
    std::shared_ptr<const VPIAssociativeSelection> key,
    std::vector<VPISelectionStep> &steps) {
  talos_rt_design_cursor_v1 childSemantic{}, childPhysical{};
  if (!semanticElement(source, semantic, childSemantic) ||
      talos_rt_cached_vpi_value_element_type(source->owner->context,
                                             source->cursor, childSemantic,
                                             &childPhysical) != TALOS_RT_OK)
    return false;
  talos_rt_design_type_info_v1 childType{};
  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access ||
      access->accessKind !=
          talos::reflection::VPIIndexedAccessKind::VariableElement ||
      talos_rt_cached_design_type_info(source->owner->context, childPhysical,
                                       &childType) != TALOS_RT_OK ||
      steps.size() > UINT32_MAX)
    return false;
  VPISelectionStep step;
  step.physicalType = childPhysical;
  step.semanticType = childSemantic;
  step.bitWidth = childType.bit_width;
  step.selectionOrdinal = static_cast<uint32_t>(steps.size());
  step.exactVpiType =
      indexedResultType(source, *access, childSemantic,
                        childType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
                            !(childType.flags & TALOS_RT_DESIGN_TYPE_PACKED),
                        false);
  if (!step.exactVpiType)
    return false;
  step.arrayDimension = step.managedContainer = true;
  step.associativeKey = std::move(key);
  steps.push_back(std::move(step));
  return true;
}

} // namespace

bool vpi::appendIndexedSelection(
    __vpiHandle *source, talos::reflection::VPIIndexedAccessKind accessKind,
    int64_t index, std::vector<VPISelectionStep> &steps) {
  talos_rt_design_info_v1 object{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &object) != TALOS_RT_OK ||
      object.type_offset == 0) {
    setError(source->owner, "indexed VPI object has no physical type",
             vpiNotice);
    return false;
  }
  talos_rt_design_cursor_v1 physical{
      steps.empty() ? object.type_offset : steps.back().physicalType.offset};
  talos_rt_design_cursor_v1 semantic{};
  if (!steps.empty())
    semantic = steps.back().semanticType;
  else
    (void)talos_rt_cached_design_semantic_root(source->owner->context,
                                               source->cursor, &semantic);
  if (!steps.empty() && steps.back().suppressSemanticDimension)
    return false;

  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access || access->accessKind != accessKind)
    return false;

  talos_rt_design_type_info_v1 type{};
  if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &type) != TALOS_RT_OK) {
    setError(source->owner, "indexed VPI type metadata lookup failed",
             vpiInternal);
    return false;
  }
  talos_rt_design_semantic_type_info_v1 semanticInfo{};
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY &&
      isVirtualInterfaceSequence(source, semantic)) {
    if (index < INT32_MIN || index > INT32_MAX ||
        type.kind != TALOS_RT_DESIGN_TYPE_SCALAR || type.bit_width != 64 ||
        type.flags != 0)
      return false;
    std::vector<std::shared_ptr<const VPIAssociativeSelection>> keys;
    if (!interfaceAssociativeKeys(source, steps, semantic, keys))
      return false;
    for (auto &key : keys)
      if (snapshotIndexEquals(*key->expression, static_cast<PLI_INT32>(index)))
        return appendInterfaceAssociativeSelection(source, semantic,
                                                   std::move(key), steps);
    return false;
  }
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      (semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
       semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE) &&
      isVirtualInterfaceSequence(source, semantic)) {
    if (index < 0 || type.kind != TALOS_RT_DESIGN_TYPE_SCALAR ||
        type.bit_width != 64 || type.flags != 0)
      return false;
    talos_rt_design_cursor_v1 childSemantic{}, childPhysical{};
    if (!semanticElement(source, semantic, childSemantic) ||
        talos_rt_cached_vpi_value_element_type(source->owner->context,
                                               source->cursor, childSemantic,
                                               &childPhysical) != TALOS_RT_OK) {
      setError(source->owner, "virtual-interface array layout is unavailable",
               vpiNotice);
      return false;
    }
    talos_rt_design_type_info_v1 childType{};
    if (talos_rt_cached_design_type_info(source->owner->context, childPhysical,
                                         &childType) != TALOS_RT_OK)
      return false;
    ManagedExecutionScope managed(source->owner->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
      return false;
    uint64_t word = 0;
    VPIContainerElementSnapshot selected;
    if (!readManagedSelectionWord(source, steps, word) ||
        !sequentialContainerElement(source, semantic, word,
                                    static_cast<uint64_t>(index), selected))
      return false;
    const uint32_t resultType =
        indexedResultType(source, *access, childSemantic,
                          childType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
                              !(childType.flags & TALOS_RT_DESIGN_TYPE_PACKED),
                          false);
    if (!resultType || steps.size() > UINT32_MAX)
      return false;
    VPISelectionStep step;
    step.physicalType = childPhysical;
    step.semanticType = childSemantic;
    step.bitWidth = childType.bit_width;
    step.index = index;
    step.selectionOrdinal = static_cast<uint32_t>(steps.size());
    step.exactVpiType = resultType;
    step.arrayDimension = step.managedContainer = true;
    steps.push_back(step);
    return true;
  }
  // Other dynamic arrays, queues and associative arrays keep their elements
  // in the managed container their storage references.
  if (semantic.offset && semanticTypeInfo(source, semantic, semanticInfo) &&
      isManagedArrayKind(semanticInfo.kind)) {
    noticeManagedElementsUnavailable(source->owner);
    return false;
  }
  const bool isArray = type.kind == TALOS_RT_DESIGN_TYPE_ARRAY;
  const bool packed = (type.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
  if ((!isArray && (!packed || type.bit_width <= 1)) ||
      (isArray && type.element_type.offset == 0))
    return false;
  if (!isArray && !supportsPackedBitSelect(source, semantic, currentType))
    return false;

  uint64_t ordinal = 0, extent = 0;
  if (!sourceIndexOrdinal(type.range_left, type.range_right, index, ordinal,
                          extent))
    return false;

  talos_rt_design_cursor_v1 selectedPhysical = physical;
  talos_rt_design_type_info_v1 selectedType = type;
  uint64_t selectedWidth = 1;
  if (isArray) {
    selectedPhysical = type.element_type;
    if (talos_rt_cached_design_type_info(source->owner->context,
                                         selectedPhysical,
                                         &selectedType) != TALOS_RT_OK) {
      setError(source->owner, "indexed VPI element type lookup failed",
               vpiInternal);
      return false;
    }
    selectedWidth = selectedType.bit_width;
  }
  uint64_t storageOrdinal = packed ? extent - 1 - ordinal : ordinal;
  uint64_t stride = isArray ? type.bit_width / extent : selectedWidth;
  if (selectedWidth == 0 ||
      storageOrdinal > (std::numeric_limits<uint64_t>::max() / stride)) {
    setError(source->owner, "indexed VPI bit offset overflow", vpiInternal);
    return false;
  }
  uint64_t delta = storageOrdinal * stride;
  uint64_t previousOffset = steps.empty() ? 0 : steps.back().bitOffset;
  if (delta > std::numeric_limits<uint64_t>::max() - previousOffset) {
    setError(source->owner, "indexed VPI cumulative offset overflow",
             vpiInternal);
    return false;
  }

  talos_rt_design_cursor_v1 selectedSemantic = semantic;
  if (isArray && semantic.offset != 0) {
    talos_rt_design_cursor_v1 element{};
    if (!semanticElement(source, semantic, element))
      return false;
    selectedSemantic = element;
  }
  bool terminalBit = !isArray;
  if (isArray && packed && selectedWidth == 1 &&
      selectedType.kind == TALOS_RT_DESIGN_TYPE_SCALAR) {
    uint32_t publicTypespec =
        selectedSemantic.offset == 0
            ? 0
            : semanticTypespecKind(source->owner, selectedSemantic);
    terminalBit = publicTypespec == 0 || publicTypespec == vpiBitTypespec ||
                  publicTypespec == vpiLogicTypespec;
  }
  bool selectedPhysicalUnpackedArray =
      selectedType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
      (selectedType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0;
  uint32_t resultType =
      indexedResultType(source, *access, selectedSemantic,
                        selectedPhysicalUnpackedArray, terminalBit);
  if (resultType == 0)
    return false;
  bool aggregateBoundary =
      !isArray && (type.kind == TALOS_RT_DESIGN_TYPE_STRUCT ||
                   type.kind == TALOS_RT_DESIGN_TYPE_UNION);
  if (steps.size() > UINT32_MAX) {
    setError(source->owner, "indexed VPI selection depth exceeds ABI",
             vpiInternal);
    return false;
  }
  steps.push_back({selectedPhysical,
                   selectedSemantic,
                   previousOffset + delta,
                   selectedWidth,
                   index,
                   static_cast<uint32_t>(steps.size()),
                   resultType,
                   {},
                   packed,
                   isArray,
                   false,
                   aggregateBoundary,
                   terminalBit});
  return true;
}

bool vpi::appendAggregateMemberSelection(
    __vpiHandle *source, talos::reflection::VPIIndexedAccessKind accessKind,
    uint32_t edgeIndex, std::vector<VPISelectionStep> &steps) {
  talos_rt_design_info_v1 object{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &object) != TALOS_RT_OK ||
      object.type_offset == 0)
    return false;
  talos_rt_design_cursor_v1 physical{
      steps.empty() ? object.type_offset : steps.back().physicalType.offset};
  talos_rt_design_cursor_v1 semantic{};
  if (!steps.empty())
    semantic = steps.back().semanticType;
  else if (talos_rt_cached_design_semantic_root(source->owner->context,
                                                source->cursor,
                                                &semantic) != TALOS_RT_OK)
    return false;

  uint32_t currentType = steps.empty()
                             ? static_cast<uint32_t>(vpiTypeForHandle(source))
                             : steps.back().exactVpiType;
  const auto *access = talos::reflection::findVPIIndexedAccess(currentType);
  if (!access || access->accessKind != accessKind)
    return false;

  talos_rt_design_type_info_v1 aggregate{};
  talos_rt_design_semantic_type_info_v1 semanticInfo{};
  if (talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &aggregate) != TALOS_RT_OK ||
      (aggregate.kind != TALOS_RT_DESIGN_TYPE_STRUCT &&
       aggregate.kind != TALOS_RT_DESIGN_TYPE_UNION) ||
      !semanticTypeInfo(source, semantic, semanticInfo) ||
      (semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION &&
       semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    return false;

  talos_rt_design_semantic_type_edge_v1 edge{};
  if (!semanticEdge(source, semantic, edgeIndex, edge) ||
      edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER)
    return false;
  talos_rt_design_cursor_v1 field{};
  talos_rt_design_type_info_v1 fieldInfo{};
  talos_rt_design_type_info_v1 selectedType{};
  if (talos_rt_cached_design_type_child(source->owner->context, physical,
                                        edge.ordinal, &field) != TALOS_RT_OK ||
      talos_rt_cached_design_type_info(source->owner->context, field,
                                       &fieldInfo) != TALOS_RT_OK ||
      fieldInfo.kind != TALOS_RT_DESIGN_TYPE_FIELD ||
      fieldInfo.element_type.offset == 0 ||
      talos_rt_cached_design_type_info(source->owner->context,
                                       fieldInfo.element_type,
                                       &selectedType) != TALOS_RT_OK)
    return false;

  const bool unpackedArray =
      selectedType.kind == TALOS_RT_DESIGN_TYPE_ARRAY &&
      (selectedType.flags & TALOS_RT_DESIGN_TYPE_PACKED) == 0;
  uint32_t resultType =
      indexedResultType(source, *access, edge.child, unpackedArray, false);
  if (resultType == 0 || steps.size() > UINT32_MAX)
    return false;
  uint64_t previousOffset = steps.empty() ? 0 : steps.back().bitOffset;
  if (fieldInfo.packed_offset > UINT64_MAX - previousOffset)
    return false;
  steps.push_back({fieldInfo.element_type, edge.child,
                   previousOffset + fieldInfo.packed_offset,
                   fieldInfo.bit_width, static_cast<int64_t>(edge.ordinal),
                   edgeIndex, resultType, semantic,
                   (aggregate.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0, false,
                   true, false, false});
  return true;
}

vpiHandle vpi::handleByAggregateMember(__vpiHandle *source,
                                       uint32_t edgeIndex) {
  if (!source || (source->form != VPIObjectForm::Design &&
                  source->form != VPIObjectForm::Indexed))
    return nullptr;
  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access || access->accessKind ==
                     talos::reflection::VPIIndexedAccessKind::RelationElement)
    return nullptr;
  TALOS_RT_TRY {
    std::vector<VPISelectionStep> steps;
    uint32_t rootType = sourceType;
    auto accessKind = access->accessKind;
    if (source->form == VPIObjectForm::Indexed) {
      rootType = source->selectionRootType;
      accessKind = source->selectionAccessKind;
      steps = source->selectionSteps;
    }
    if (!appendAggregateMemberSelection(source, accessKind, edgeIndex, steps))
      return nullptr;
    const auto *rootAccess = talos::reflection::findVPIIndexedAccess(rootType);
    if (!rootAccess || rootAccess->accessKind != accessKind ||
        !talos::reflection::indexedVPIResultAllowed(*rootAccess,
                                                    steps.back().exactVpiType))
      return nullptr;
    return makeIndexedHandle(source, rootType, accessKind, std::move(steps));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate aggregate-member VPI handle",
             vpiSystem);
    return nullptr;
  }
}

namespace {

vpiHandle makeRelationIndexedHandle(__vpiHandle *source, uint32_t rootType,
                                    std::vector<VPISelectionStep> steps,
                                    uint64_t remainingElements,
                                    int64_t nextLeft, int64_t nextRight) {
  if (!source || steps.empty())
    return nullptr;
  talos_rt_design_info_v1 info{};
  if (talos_rt_cached_design_info(source->owner->context, source->cursor,
                                  &info) != TALOS_RT_OK) {
    setError(source->owner, "relation-indexed VPI metadata lookup failed",
             vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Indexed;
    handle->cursor = source->cursor;
    handle->semanticCursor = steps.back().semanticType;
    handle->exactVpiType = rootType;
    handle->statement = false;
    handle->protectedObject = source->protectedObject;
    handle->allocationScheme = source->allocationScheme;
    handle->classDefinitionOrigin = source->classDefinitionOrigin;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->selectionRootType = rootType;
    handle->selectionAccessKind =
        talos::reflection::VPIIndexedAccessKind::RelationElement;
    handle->selectionBitOffset = steps.back().bitOffset;
    handle->selectionSteps = std::move(steps);
    handle->hasInfo = true;
    handle->info = info;
    handle->info.type_offset = 0;
    handle->info.bit_width = remainingElements;
    handle->info.range_left = nextLeft;
    handle->info.range_right = nextRight;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate relation-indexed VPI handle",
             vpiSystem);
    return nullptr;
  }
}

} // namespace

vpiHandle vpi::handleRelationByIndices(
    __vpiHandle *source,
    const talos::reflection::VPIIndexedAccessDescriptor &access,
    PLI_INT32 count, const PLI_INT32 *indices) {
  VPIRelationIndexInfo indexInfo{};
  if (talos_rt_cached_vpi_relation_index(source->owner->context, source->cursor,
                                         &indexInfo) != TALOS_RT_OK)
    return nullptr;
  size_t priorCount = source->form == VPIObjectForm::Indexed
                          ? source->selectionSteps.size()
                          : 0;
  if (priorCount > indexInfo.dimensionCount ||
      static_cast<uint64_t>(count) > indexInfo.dimensionCount - priorCount)
    return nullptr;

  TALOS_RT_TRY {
    std::vector<int64_t> requested;
    requested.reserve(priorCount + static_cast<size_t>(count));
    if (source->form == VPIObjectForm::Indexed)
      for (const VPISelectionStep &step : source->selectionSteps)
        requested.push_back(step.index);
    for (PLI_INT32 position = 0; position != count; ++position)
      requested.push_back(indices[position]);

    std::vector<VPISelectionStep> steps;
    steps.reserve(requested.size());
    uint64_t flattened = 0;
    talos_rt_design_cursor_v1 semantic{};
    (void)talos_rt_cached_design_semantic_root(source->owner->context,
                                               source->cursor, &semantic);
    for (size_t dimension = 0; dimension != requested.size(); ++dimension) {
      uint64_t ordinal = 0;
      uint64_t extent = 0;
      if (indexInfo.sparse) {
        uint32_t sparseOrdinal = 0;
        if (dimension != 0 ||
            talos_rt_cached_vpi_relation_index_key(
                source->owner->context, indexInfo, requested[dimension],
                &sparseOrdinal) != TALOS_RT_OK)
          return nullptr;
        ordinal = sparseOrdinal;
        extent = indexInfo.elementCount;
      } else {
        int64_t left = 0, right = 0;
        if (talos_rt_cached_vpi_relation_index_dimension(
                source->owner->context, indexInfo,
                static_cast<uint32_t>(dimension), &left,
                &right) != TALOS_RT_OK ||
            !sourceIndexOrdinal(left, right, requested[dimension], ordinal,
                                extent))
          return nullptr;
      }
      if (extent == 0 || ordinal > UINT32_MAX ||
          flattened > (UINT32_MAX - ordinal) / extent)
        return nullptr;
      flattened = flattened * extent + ordinal;
      bool packed = false;
      if (semantic.offset != 0) {
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticTypeInfo(source, semantic, semanticInfo))
          return nullptr;
        packed = semanticInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY;
        talos_rt_design_cursor_v1 element{};
        if (!semanticElement(source, semantic, element))
          return nullptr;
        semantic = element;
      }
      steps.push_back({{},
                       semantic,
                       flattened,
                       0,
                       requested[dimension],
                       static_cast<uint32_t>(dimension),
                       access.unpackedFallback,
                       {},
                       packed,
                       true,
                       false,
                       false,
                       false});
    }

    if (requested.size() == indexInfo.dimensionCount) {
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(
              source->owner->context, source->cursor, access.relationSelector,
              true, &range) != TALOS_RT_OK ||
          range.count != indexInfo.elementCount || flattened >= range.count)
        return nullptr;
      talos_rt_design_cursor_v1 target{};
      uint32_t targetType = 0;
      bool targetIsStatement = false;
      if (talos_rt_cached_vpi_relation_target(
              source->owner->context, range.first + flattened, &target,
              &targetType, &targetIsStatement) != TALOS_RT_OK ||
          targetIsStatement ||
          !talos::reflection::indexedVPIResultAllowed(access, targetType))
        return nullptr;
      return makeHandle(source->owner, target, targetType, false,
                        talos::runtime::hasClassDefinitionValueOrigin(
                            static_cast<uint32_t>(vpiTypeForHandle(source)),
                            source->classDefinitionOrigin, targetType),
                        source->protectedObject);
    }

    uint64_t remaining = 1;
    int64_t nextLeft = 0, nextRight = 0;
    for (uint32_t dimension = static_cast<uint32_t>(requested.size());
         dimension != indexInfo.dimensionCount; ++dimension) {
      int64_t left = 0, right = 0;
      if (indexInfo.sparse || talos_rt_cached_vpi_relation_index_dimension(
                                  source->owner->context, indexInfo, dimension,
                                  &left, &right) != TALOS_RT_OK)
        return nullptr;
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(left, right, left, ordinal, extent) ||
          remaining > UINT32_MAX / extent)
        return nullptr;
      if (dimension == requested.size()) {
        nextLeft = left;
        nextRight = right;
      }
      remaining *= extent;
    }
    return makeRelationIndexedHandle(source, access.sourceType,
                                     std::move(steps), remaining, nextLeft,
                                     nextRight);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not perform relation-indexed VPI access",
             vpiSystem);
    return nullptr;
  }
}

// A selected bit owns only itself and an alias of its copied parent arena.
// Wider values never allocate one node per bit merely to support indexing.
std::shared_ptr<const VPISnapshotValue>
vpi::snapshotBitSelection(__vpiHandle *source,
                          std::shared_ptr<const VPISnapshotValue> parent,
                          int64_t index) {
  if (!parent->variableView || !parent->integral || parent->array ||
      parent->bitWidth == 0 ||
      !talos::reflection::findVPIIndexedAccess(parent->exactType))
    return {};
  talos_rt_design_semantic_type_info_v1 semantic{};
  if (!semanticTypeInfo(source, parent->semantic, semantic))
    return {};
  int64_t left = parent->bitWidth - 1, right = 0;
  if (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) {
    left = semantic.range_left;
    right = semantic.range_right;
  }
  uint64_t ordinal = 0, extent = 0;
  if (!sourceIndexOrdinal(left, right, index, ordinal, extent) ||
      extent != parent->bitWidth)
    return {};
  TALOS_RT_TRY {
    using Owner =
        std::pair<std::shared_ptr<const VPISnapshotValue>, VPISnapshotValue>;
    auto owner = std::make_shared<Owner>();
    owner->first = std::move(parent);
    const auto &original = *owner->first;
    auto &bit = owner->second;
    bit.semantic = original.semantic;
    bit.parent = &original;
    bit.exactType = talos::reflection::findVPIIndexedAccess(original.exactType)
                        ->terminalResult;
    bit.bitWidth = 1;
    bit.variableView = bit.integral = bit.bitSelection = true;
    bit.readable = original.readable;
    bit.parentOrdinal = ordinal;
    bit.bitIndex = index;
    const uint64_t offset = extent - ordinal - 1;
    bit.value.assign(1, bit.readable
                            ? (original.value[offset / 64] >> (offset % 64)) & 1
                            : 0);
    bit.unknown.assign(
        1, bit.readable ? (original.unknown[offset / 64] >> (offset % 64)) & 1
                        : 0);
    return std::shared_ptr<const VPISnapshotValue>(owner, &bit);
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate copied bit selection",
             vpiSystem);
    return {};
  }
}

namespace {

bool snapshotIndexEquals(const VPISnapshotValue &key, PLI_INT32 index) {
  if (!key.integral || !key.readable || !key.bitWidth)
    return false;
  // PLI_INT32 denotes a signed integer expression. Ordinary typed indices use
  // assignment conversion to the declared packed key width; wildcard indices
  // are unsigned and retain the input expression's 32-bit representation.
  if (key.unsignedIndex && key.bitWidth > 32)
    return false;
  for (uint64_t bit = 0; bit != key.bitWidth; ++bit) {
    const bool expected =
        bit < 32 ? (static_cast<uint32_t>(index) >> bit) & 1 : index < 0;
    if ((key.unknown[bit / 64] >> (bit % 64)) & 1 ||
        (((key.value[bit / 64] >> (bit % 64)) & 1) != expected))
      return false;
  }
  if (key.unsignedIndex && key.bitWidth < 32 &&
      (static_cast<uint32_t>(index) >> key.bitWidth) != 0)
    return false;
  return true;
}

} // namespace

vpiHandle vpi::handleByIndices(vpiHandle opaque, PLI_INT32 count,
                               const PLI_INT32 *indices,
                               bool directNameLookup) {
  __vpiHandle *source = validate(opaque, VPIHandleKind::Object);
  if (!source)
    return nullptr;
  // A direct hierarchical name may identify a protected object; the returned
  // handle retains that protection and gates subsequent access.  In contrast,
  // vpi_handle_by_index is an operation on an existing protected handle and is
  // denied by IEEE 1800's protected-object rules.
  if (!directNameLookup && !allowProtectedSource(source, "indexed access"))
    return nullptr;
  if (rejectUnavailableVariableValue(source))
    return nullptr;
  if (count <= 0 || !indices) {
    setError(source->owner, "VPI indexed access requires at least one index");
    return nullptr;
  }
  if (source->form == VPIObjectForm::SnapshotValue) {
    auto selected = source->snapshot;
    for (PLI_INT32 position = 0; position != count; ++position) {
      if (!selected->variableView ||
          !talos::reflection::findVPIIndexedAccess(selected->exactType))
        return nullptr;
      if (!selected->array) {
        selected = snapshotBitSelection(source, selected, indices[position]);
        if (!selected)
          return nullptr;
        continue;
      }
      if (selected->associative) {
        size_t ordinal = 0;
        while (ordinal != selected->indices.size() &&
               !snapshotIndexEquals(*selected->indices[ordinal],
                                    indices[position]))
          ++ordinal;
        if (ordinal == selected->indices.size())
          return nullptr;
        selected = std::shared_ptr<const VPISnapshotValue>(
            selected, selected->children[ordinal]);
        continue;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(selected->arrayLeft, selected->arrayRight,
                              indices[position], ordinal, extent) ||
          ordinal >= selected->children.size())
        return nullptr;
      selected = std::shared_ptr<const VPISnapshotValue>(
          selected, selected->children[ordinal]);
    }
    return makeSnapshotHandle(source->owner, source->cursor,
                              std::move(selected));
  }
  if (source->form != VPIObjectForm::Design &&
      source->form != VPIObjectForm::Indexed)
    return nullptr;

  const uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access)
    return nullptr;

  if (access->accessKind ==
          talos::reflection::VPIIndexedAccessKind::RelationElement &&
      !isStoredClassEventArray(source)) {
    __vpiHandle *current = source;
    vpiHandle result = nullptr;
    bool ownsCurrent = false;
    PLI_INT32 position = 0;
    while (position != count) {
      uint32_t currentType = static_cast<uint32_t>(vpiTypeForHandle(current));
      const auto *currentAccess =
          talos::reflection::findVPIIndexedAccess(currentType);
      VPIRelationIndexInfo indexInfo{};
      size_t priorCount = current->form == VPIObjectForm::Indexed
                              ? current->selectionSteps.size()
                              : 0;
      if (!currentAccess ||
          currentAccess->accessKind !=
              talos::reflection::VPIIndexedAccessKind::RelationElement ||
          talos_rt_cached_vpi_relation_index(current->owner->context,
                                             current->cursor,
                                             &indexInfo) != TALOS_RT_OK ||
          priorCount >= indexInfo.dimensionCount) {
        if (ownsCurrent)
          current->owner->handles.erase(current->token);
        return nullptr;
      }
      size_t available = indexInfo.dimensionCount - priorCount;
      PLI_INT32 take = static_cast<PLI_INT32>(
          std::min<size_t>(available, static_cast<size_t>(count - position)));
      result = handleRelationByIndices(current, *currentAccess, take,
                                       indices + position);
      if (ownsCurrent)
        current->owner->handles.erase(current->token);
      if (!result)
        return nullptr;
      position += take;
      if (position == count)
        return result;
      current = validate(result, VPIHandleKind::Object);
      if (!current)
        return nullptr;
      ownsCurrent = true;
    }
    return result;
  }

  uint32_t rootType = sourceType;
  auto accessKind = access->accessKind;
  std::vector<VPISelectionStep> steps;
  TALOS_RT_TRY {
    if (source->form == VPIObjectForm::Indexed) {
      rootType = source->selectionRootType;
      accessKind = source->selectionAccessKind;
      if (access->accessKind != accessKind)
        return nullptr;
      steps = source->selectionSteps;
    }
    for (PLI_INT32 position = 0; position != count; ++position)
      if (!appendIndexedSelection(source, accessKind, indices[position], steps))
        return nullptr;

    const auto *rootAccess = talos::reflection::findVPIIndexedAccess(rootType);
    if (!rootAccess || rootAccess->accessKind != accessKind || steps.empty() ||
        !talos::reflection::indexedVPIResultAllowed(*rootAccess,
                                                    steps.back().exactVpiType))
      return nullptr;
    return makeIndexedHandle(source, rootType, accessKind, std::move(steps));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate indexed VPI selection",
             vpiSystem);
    return nullptr;
  }
}

namespace {

bool parseHierarchicalIndex(const std::string &name, size_t begin, size_t end,
                            PLI_INT32 &result) {
  if (begin == end)
    return false;
  bool negative = name[begin] == '-';
  if (negative && ++begin == end)
    return false;
  uint64_t magnitude = 0;
  const uint64_t limit = negative ? uint64_t{INT32_MAX} + 1 : INT32_MAX;
  for (size_t position = begin; position != end; ++position) {
    char digit = name[position];
    if (digit < '0' || digit > '9')
      return false;
    unsigned value = static_cast<unsigned>(digit - '0');
    if (magnitude > (limit - value) / 10)
      return false;
    magnitude = magnitude * 10 + value;
  }
  result = negative ? magnitude == uint64_t{INT32_MAX} + 1
                          ? INT32_MIN
                          : -static_cast<PLI_INT32>(magnitude)
                    : static_cast<PLI_INT32>(magnitude);
  return true;
}

} // namespace

vpiHandle vpi::handleSyntheticSelectionByName(VPIState *state,
                                              const std::string &name,
                                              bool classDefinitionOrigin) {
  if (!state || name.empty())
    return nullptr;
  vpiHandle current = nullptr;
  TALOS_RT_TRY {
    talos_rt_design_cursor_v1 cursor{};
    size_t baseEnd = name.size();
    for (; baseEnd != 0; --baseEnd) {
      if (baseEnd != name.size() && name[baseEnd] != '[' &&
          name[baseEnd] != '.')
        continue;
      if (designLookupByName(state, name.substr(0, baseEnd), cursor))
        break;
    }
    if (baseEnd == 0 || baseEnd == name.size())
      return nullptr;
    talos_rt_design_info_v1 info{};
    uint32_t exactType = 0;
    if (talos_rt_cached_design_info(state->context, cursor, &info) !=
            TALOS_RT_OK ||
        talos_rt_cached_vpi_type(state->context, cursor, &exactType) !=
            TALOS_RT_OK ||
        exactType == 0 ||
        (info.capabilities & TALOS_RT_DESIGN_CAP_INTERNAL) != 0)
      return nullptr;
    current =
        makeHandle(state, cursor, exactType, false, classDefinitionOrigin);
    if (!current)
      return nullptr;
    size_t position = baseEnd;
    while (position != name.size()) {
      __vpiHandle *source = findHandle(current);
      if (!source)
        return nullptr;
      vpiHandle next = nullptr;
      if (name[position] == '[') {
        size_t close = name.find(']', position + 1);
        PLI_INT32 index = 0;
        if (close == std::string::npos ||
            !parseHierarchicalIndex(name, position + 1, close, index)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        next = handleByIndices(current, 1, &index,
                               /*directNameLookup=*/true);
        position = close + 1;
      } else if (name[position] == '.') {
        size_t end = name.find_first_of(".[", position + 1);
        if (end == std::string::npos)
          end = name.size();
        if (end == position + 1) {
          state->handles.erase(source->token);
          return nullptr;
        }
        uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
        if (!talos::reflection::findVPITraversal(
                sourceType, vpiMember,
                talos::reflection::VPITraversalMode::Iterate)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        talos_rt_design_cursor_v1 semantic{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(source, semantic) ||
            !semanticTypeInfo(source, semantic, semanticInfo)) {
          state->handles.erase(source->token);
          return nullptr;
        }
        for (uint32_t edgeIndex = 0; edgeIndex != semanticInfo.edge_count;
             ++edgeIndex) {
          talos_rt_design_semantic_type_edge_v1 edge{};
          if (!semanticEdge(source, semantic, edgeIndex, edge))
            break;
          if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER &&
              edge.name_size == end - position - 1 &&
              std::memcmp(edge.name, name.data() + position + 1,
                          static_cast<size_t>(edge.name_size)) == 0) {
            next = handleByAggregateMember(source, edgeIndex);
            break;
          }
        }
        position = end;
      } else {
        state->handles.erase(source->token);
        return nullptr;
      }
      state->handles.erase(source->token);
      if (!next)
        return nullptr;
      current = next;
    }
    return current;
  }
  TALOS_RT_CATCH_ALL {
    state->handles.erase(reinterpret_cast<uintptr_t>(current));
    setError(state, "could not resolve synthetic hierarchical VPI name",
             vpiSystem);
    return nullptr;
  }
}

size_t vpi::indexedParentPrefixCount(const __vpiHandle *handle) {
  if (!handle || handle->selectionSteps.empty() ||
      handle->exactVpiType == vpiPortBit)
    return 0;
  if (handle->selectionSteps.back().memberSelection)
    return handle->selectionSteps.size() - 1;
  if (handle->selectionSteps.back().aggregateBoundary)
    return handle->selectionSteps.size() - 1;
  const bool packed = handle->selectionSteps.back().packed;
  size_t firstInGroup = handle->selectionSteps.size() - 1;
  while (firstInGroup != 0 &&
         !handle->selectionSteps[firstInGroup - 1].memberSelection &&
         handle->selectionSteps[firstInGroup - 1].packed == packed)
    --firstInGroup;
  return firstInGroup;
}

namespace {

bool isUnpackedDimension(uint32_t kind) {
  return kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY;
}

} // namespace

// A function's return relation names the existing variable declaration; it
// never denotes an invocation result or causes the function to execute.
bool vpi::functionReturnVariable(__vpiHandle *function, __vpiHandle &variable) {
  VPIRelationRange range{};
  talos_rt_design_cursor_v1 cursor{};
  uint32_t kind = 0;
  bool statement = false;
  if (talos_rt_cached_vpi_relation_range(function->owner->context,
                                         function->cursor, vpiReturn, false,
                                         &range) != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_target(function->owner->context, range.first,
                                          &cursor, &kind,
                                          &statement) != TALOS_RT_OK ||
      statement)
    return false;
  variable.owner = function->owner;
  variable.cursor = cursor;
  variable.exactVpiType = kind;
  variable.protectedObject = function->protectedObject;
  return true;
}

PLI_INT32 vpi::functionReturnProperty(__vpiHandle *function,
                                      PLI_INT32 property) {
  __vpiHandle variable;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_design_semantic_type_info_v1 type{};
  auto unavailable = [&]() {
    setError(function->owner,
             "function return property requires retained static type facts",
             vpiNotice);
    return vpiUndefined;
  };
  if (!functionReturnVariable(function, variable) ||
      !semanticCursorFor(&variable, semantic) ||
      !semanticTypeInfo(&variable, semantic, type))
    return unavailable();
  if (property == vpiSigned)
    return (type.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0;
  uint64_t width = 0;
  bool packed = (type.kind >= TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL &&
                 type.kind <= TALOS_RT_DESIGN_SEMANTIC_TIME) ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
                type.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  if (packed && talos_rt_cached_design_semantic_bit_width(
                    function->owner->context, semantic, &width) == TALOS_RT_OK)
    return static_cast<PLI_INT32>(std::min<uint64_t>(width, INT32_MAX));
  if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
      type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION)
    return static_cast<PLI_INT32>(
        std::min<uint32_t>(type.edge_count, INT32_MAX));
  if (type.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    talos_rt_design_info_v1 info{};
    uint64_t count = 0;
    if (infoFor(&variable, info) && info.type_offset &&
        unpackedArrayElementCount(&variable, {info.type_offset}, count))
      return static_cast<PLI_INT32>(std::min<uint64_t>(count, INT32_MAX));
  }
  // In particular, a string return's length is invocation-dependent.
  return unavailable();
}

bool vpi::isDimensionForTypespec(uint32_t publicType, uint32_t semanticKind,
                                 uint32_t semanticFlags,
                                 bool suppressDimension) {
  if (suppressDimension)
    return false;
  if (publicType == vpiArrayTypespec)
    return isUnpackedDimension(semanticKind);
  if (publicType == vpiBitTypespec || publicType == vpiLogicTypespec ||
      publicType == vpiPackedArrayTypespec) {
    if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY)
      return true;
    return (semanticFlags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0 &&
           (semanticKind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_REG);
  }
  return false;
}

bool vpi::isDimensionForVPIObject(uint32_t publicType, uint32_t semanticKind,
                                  uint32_t semanticFlags,
                                  bool suppressDimension) {
  if (publicType == vpiIODecl) {
    if (suppressDimension)
      return false;
    if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
        isUnpackedDimension(semanticKind))
      return true;
    return (semanticFlags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0 &&
           (semanticKind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
            semanticKind == TALOS_RT_DESIGN_SEMANTIC_REG);
  }
  if (isDimensionForTypespec(publicType, semanticKind, semanticFlags,
                             suppressDimension))
    return true;
  if (suppressDimension)
    return false;
  const auto *access = talos::reflection::findVPIIndexedAccess(publicType);
  if (!access)
    return false;
  using AccessKind = talos::reflection::VPIIndexedAccessKind;
  if (access->accessKind == AccessKind::VariableElement ||
      access->accessKind == AccessKind::NetElement) {
    // Unpacked array ranges end before their element's packed dimensions.
    // Packed variables exclude an enum base or an aggregate's implicit range.
    if (publicType == access->unpackedFallback)
      return isUnpackedDimension(semanticKind);
    return isDimensionForTypespec(vpiPackedArrayTypespec, semanticKind,
                                  semanticFlags);
  }
  return access->accessKind == AccessKind::RelationElement &&
         (semanticKind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
          semanticKind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY);
}

bool vpi::collectInterfaceArraySelections(
    __vpiHandle *source,
    std::vector<std::vector<VPISelectionStep>> &selections) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic) ||
      !isVirtualInterfaceSequence(source, semantic))
    return false;
  TALOS_RT_TRY {
    struct Pending {
      talos_rt_design_cursor_v1 semantic;
      std::vector<VPISelectionStep> steps;
    };
    std::vector<Pending> pending;
    pending.push_back({semantic, source->selectionSteps});
    while (!pending.empty()) {
      Pending current = std::move(pending.back());
      pending.pop_back();
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, current.semantic, info))
        return false;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
        selections.push_back(std::move(current.steps));
        continue;
      }
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY) {
        std::vector<std::shared_ptr<const VPIAssociativeSelection>> keys;
        talos_rt_design_cursor_v1 child{};
        if (!semanticElement(source, current.semantic, child) ||
            !interfaceAssociativeKeys(source, current.steps, current.semantic,
                                      keys))
          return false;
        for (size_t ordinal = keys.size(); ordinal != 0;) {
          auto selected = current.steps;
          if (!appendInterfaceAssociativeSelection(source, current.semantic,
                                                   keys[--ordinal], selected))
            return false;
          pending.push_back({child, std::move(selected)});
        }
        continue;
      }
      int64_t left = 0, right = 0;
      uint64_t count = 0;
      if (!interfaceArrayExtent(source, current.steps, current.semantic, left,
                                right, count))
        return false;
      talos_rt_design_cursor_v1 child{};
      if (!semanticElement(source, current.semantic, child))
        return false;
      for (uint64_t ordinal = count; ordinal != 0;) {
        --ordinal;
        __int128 index = left <= right ? static_cast<__int128>(left) + ordinal
                                       : static_cast<__int128>(left) - ordinal;
        if (index < INT64_MIN || index > INT64_MAX)
          return false;
        auto selected = current.steps;
        if (!appendIndexedSelection(
                source,
                talos::reflection::VPIIndexedAccessKind::VariableElement,
                static_cast<int64_t>(index), selected))
          return false;
        pending.push_back({child, std::move(selected)});
      }
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner,
             "could not snapshot virtual-interface array indices", vpiSystem);
    return false;
  }
}

bool vpi::readManagedSelectionWord(__vpiHandle *source,
                                   const std::vector<VPISelectionStep> &steps,
                                   uint64_t &word) {
  word = 0;
  uint64_t guardedUnknown = 0;
  const auto guarded = readTaggedSelection(
      source, steps, steps.empty() ? 0 : steps.back().bitOffset, 64, &word,
      &guardedUnknown);
  if (guarded != TALOS_RT_EOF)
    return guarded == TALOS_RT_OK && guardedUnknown == 0;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return false;
  TALOS_RT_TRY {
    std::vector<uint8_t> payload;
    bool enteredContainer = false;
    auto readAt = [&](uint64_t bitOffset, uint64_t &result) {
      result = 0;
      if (enteredContainer) {
        if (bitOffset > UINT64_MAX - 64 ||
            (bitOffset + 63) / 8 >= payload.size())
          return false;
        for (uint64_t bit = 0; bit != 64; ++bit)
          result |= static_cast<uint64_t>((payload[(bitOffset + bit) / 8] >>
                                           ((bitOffset + bit) % 8)) &
                                          1)
                    << bit;
        return true;
      }
      uint64_t unknown = 0;
      auto status = readClassMemberBits(source, source->cursor, bitOffset, 64,
                                        &result, &unknown);
      if (status == TALOS_RT_EOF)
        status =
            talos_rt_read_design_slice(source->owner->context, source->cursor,
                                       bitOffset, 64, &result, &unknown);
      return status == TALOS_RT_OK && unknown == 0;
    };
    talos_rt_design_cursor_v1 semantic{};
    if (talos_rt_cached_design_semantic_root(
            source->owner->context, source->cursor, &semantic) != TALOS_RT_OK)
      return false;
    uint64_t offset = 0;
    for (const auto &step : steps) {
      if (step.managedContainer) {
        uint64_t container = 0;
        VPIContainerElementSnapshot selected;
        bool found = readAt(offset, container);
        if (found && step.associativeKey)
          found = readInterfaceAssociativeElement(source, semantic, container,
                                                  *step.associativeKey,
                                                  selected.value);
        else if (found)
          found = step.index >= 0 &&
                  sequentialContainerElement(source, semantic, container,
                                             static_cast<uint64_t>(step.index),
                                             selected);
        if (!found) {
          if (!source->owner->errorLevel)
            setError(source->owner,
                     "virtual-interface array selection is no longer present",
                     vpiNotice);
          return false;
        }
        payload = std::move(selected.value);
        enteredContainer = true;
      }
      offset = step.bitOffset;
      semantic = step.semanticType;
    }
    if (!readAt(offset, word)) {
      setError(source->owner, "virtual-interface array state read failed",
               vpiNotice);
      return false;
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect virtual-interface array",
             vpiSystem);
    return false;
  }
}

namespace {

bool readVirtualInterfaceScope(__vpiHandle *source,
                               talos_rt_design_cursor_v1 &actual,
                               talos_rt_design_semantic_type_info_v1 &info) {
  if (source->classDefinitionOrigin) {
    setError(source->owner,
             "a lexical virtual interface variable has no readable actual",
             vpiNotice);
    return false;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "virtual interface VPI query cannot enter GC scope",
             vpiInternal);
    return false;
  }
  // Virtual interface values carry the elaborated interface scope identity.
  // A selected modport is part of the declared semantic type, not the value.
  uint64_t scopeID = 0;
  if (!readManagedStateWord(source, scopeID) || scopeID == 0)
    return false;
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic) ||
      !semanticTypeInfo(source, semantic, info) ||
      info.kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE) {
    setError(source->owner,
             "virtual interface VPI type metadata is unavailable", vpiInternal);
    return false;
  }
  uint32_t actualType = 0;
  if (talos_rt_cached_vpi_scope(source->owner->context, scopeID, &actual) !=
          TALOS_RT_OK ||
      talos_rt_cached_vpi_type(source->owner->context, actual, &actualType) !=
          TALOS_RT_OK ||
      actualType != vpiInterface) {
    setError(source->owner, "invalid virtual interface reference in VPI state",
             vpiInternal);
    return false;
  }
  return true;
}

} // namespace

vpiHandle vpi::virtualInterfaceActual(__vpiHandle *source) {
  talos_rt_design_cursor_v1 actual{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (!readVirtualInterfaceScope(source, actual, info))
    return nullptr;
  uint32_t actualType = vpiInterface;
  if (info.modport_size != 0) {
    talos_rt_design_cursor_v1 modport{};
    if (talos_rt_cached_vpi_modport(source->owner->context, actual,
                                    info.modport, info.modport_size,
                                    &modport) != TALOS_RT_OK) {
      setError(source->owner,
               "virtual interface modport metadata is unavailable",
               vpiInternal);
      return nullptr;
    }
    actual = modport;
    actualType = vpiModport;
  }
  return makeHandle(source->owner, actual, actualType);
}

bool vpi::readClockingPrefix(__vpiHandle *source, uint32_t expectedKind,
                             talos_rt_design_cursor_v1 &target) {
  auto *context = source->owner->context;
  VPIRelationRange prefix{};
  uint32_t kind = 0;
  bool statement = false;
  return talos_rt_cached_vpi_relation_range(context, source->cursor, vpiPrefix,
                                            false, &prefix) == TALOS_RT_OK &&
         prefix.count == 1 &&
         talos_rt_cached_vpi_relation_target(context, prefix.first, &target,
                                             &kind,
                                             &statement) == TALOS_RT_OK &&
         !statement && kind == expectedKind;
}

bool vpi::readVirtualClockingActual(__vpiHandle *source,
                                    talos_rt_design_cursor_v1 &actual) {
  auto *context = source->owner->context;
  talos_rt_design_cursor_v1 receiverCursor{};
  if (!readClockingPrefix(source, vpiVirtualInterfaceVar, receiverCursor))
    return false;
  __vpiHandle receiver;
  receiver.owner = source->owner;
  receiver.cursor = receiverCursor;
  receiver.exactVpiType = vpiVirtualInterfaceVar;
  inheritExpressionContext(receiver, *source);
  talos_rt_design_cursor_v1 scope{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (!readVirtualInterfaceScope(&receiver, scope, info))
    return false;

  // IEEE 1800-2023 37.48. The selected interface instance owns the actual
  // clocking declaration, even if the variable has a modport qualification.
  VPIFixedPropertyValue name{};
  VPIRelationRange blocks{};
  if (talos_rt_cached_vpi_fixed_property(context, source->cursor, vpiName,
                                         &name) != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_range(context, scope, vpiClockingBlock, true,
                                         &blocks) != TALOS_RT_OK)
    return false;
  for (uint64_t i = 0; i != blocks.count; ++i) {
    uint32_t kind = 0;
    bool statement = false;
    talos_rt_design_cursor_v1 candidate{};
    VPIFixedPropertyValue candidateName{};
    if (talos_rt_cached_vpi_relation_target(context, blocks.first + i,
                                            &candidate, &kind,
                                            &statement) == TALOS_RT_OK &&
        !statement && kind == vpiClockingBlock &&
        talos_rt_cached_vpi_fixed_property(context, candidate, vpiName,
                                           &candidateName) == TALOS_RT_OK &&
        (candidateName.stringData == name.stringData ||
         (candidateName.stringSize == name.stringSize &&
          std::memcmp(candidateName.stringData, name.stringData,
                      name.stringSize) == 0))) {
      actual = candidate;
      return true;
    }
  }
  return false;
}

namespace {

// The caller holds the context transaction and an active GC lane through use
// of this weak reference. A process token must never enter managed-pointer
// validation, even when its numerical value happens to look like an address.
// Capture reference identity without reporting an API error. Union views may
// contain bytes that are not a valid value of another overlapping member type;
// their metadata still exists, and value access reports that condition later.
talos_rt_status captureClassReference(__vpiHandle *source,
                                      talos_rt_gc_lane_v1 *lane, uint64_t word,
                                      talos_rt_design_cursor_v1 semantic,
                                      uint32_t semanticKind,
                                      VPIClassReference &reference) {
  if (word == 0)
    return TALOS_RT_OK;
  if (semanticKind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
    const auto status = talos_rt_process_object_identity(
        source->owner->context, word, &reference.identity);
    if (status != TALOS_RT_OK)
      return status;
    reference.logicalProcess = word;
    reference.semantic = semantic;
  } else {
    auto *object = talos_rt_object_from_managed_word(word);
    const BuiltinClassKind expected =
        semanticKind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX
            ? BuiltinClassKind::Mailbox
        : semanticKind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE
            ? BuiltinClassKind::Semaphore
            : BuiltinClassKind::None;
    ManagedObjectLease lease;
    if (!object || word != talos_rt_managed_word_from_object(object) ||
        talos_rt_managed_object_acquire(lane, object,
                                        expected == BuiltinClassKind::None
                                            ? TALOS_RT_MANAGED_CLASS
                                            : TALOS_RT_MANAGED_INVALID,
                                        &lease) != TALOS_RT_OK ||
        talos_rt_managed_object_context(object) != source->owner->context ||
        (expected != BuiltinClassKind::None &&
         talos_rt_builtin_class_kind(lease) != expected))
      return TALOS_RT_INVALID_HANDLE;
    reference.object = object;
    reference.identity = talos_rt_v1_object_id(object);
    if (talos_rt_managed_object_kind(object) == TALOS_RT_MANAGED_CONTAINER)
      reference.semantic = semantic;
  }
  return reference.identity && reference.identity <= INT64_MAX
             ? TALOS_RT_OK
             : TALOS_RT_INVALID_HANDLE;
}

} // namespace

bool vpi::readClassReference(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                             VPIClassReference &reference) {
  uint64_t word = 0;
  if (!readManagedStateWord(source, word))
    return false;
  if (!word)
    return true;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_design_semantic_type_info_v1 info{};
  if (semanticCursorFor(source, semantic) &&
      !semanticTypeInfo(source, semantic, info))
    return false;
  const auto status =
      captureClassReference(source, lane, word, semantic, info.kind, reference);
  if (status == TALOS_RT_OK)
    return true;
  setError(source->owner, "invalid class reference in VPI design state",
           status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
  return false;
}

vpiHandle vpi::makeClassObjectHandle(__vpiHandle *source) {
  if (source->classDefinitionOrigin) {
    setError(source->owner, "a lexical class variable has no live class object",
             vpiNotice);
    return nullptr;
  }
  ContextTransaction transaction(source->owner->context);
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "class VPI query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  VPIClassReference reference;
  if (!readClassReference(source, managed.getLane(), reference) ||
      reference.identity == 0)
    return nullptr;
  talos_rt_design_cursor_v1 typespec{};
  bool isProtected = false;
  const auto *descriptor =
      reference.object
          ? talos_rt_managed_object_class_descriptor(reference.object)
          : nullptr;
  talos_rt_status typeStatus =
      reference.semantic.offset ? TALOS_RT_EOF
      : descriptor
          ? talos_rt_cached_vpi_class_typespec(source->owner->context,
                                               descriptor->class_id, &typespec)
          : TALOS_RT_INVALID_HANDLE;
  if ((typeStatus != TALOS_RT_OK && typeStatus != TALOS_RT_EOF) ||
      (typeStatus == TALOS_RT_OK &&
       !fixedProtectionFor(source->owner, typespec, isProtected))) {
    setError(source->owner, "class VPI type metadata is unavailable",
             vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = source->owner;
    handle->form = VPIObjectForm::ClassObject;
    handle->exactVpiType = vpiClassObj;
    handle->allocationScheme = vpiDynamicScheme;
    handle->dynamicObject = reference.object;
    handle->dynamicIdentity = reference.identity;
    handle->logicalProcess = reference.logicalProcess;
    handle->cursor = reference.semantic.offset ? source->cursor : typespec;
    handle->semanticCursor = reference.semantic;
    handle->protectedObject = isProtected;
    source->owner->hasDynamicHandles |= reference.object != nullptr;
    return keepHandle(source->owner, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI class object handle",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle vpi::classObjectTypespec(__vpiHandle *handle) {
  if (handle->semanticCursor.offset)
    return makeTypespecHandle(handle->owner, handle->cursor,
                              handle->semanticCursor, false);
  ManagedExecutionScope managed(handle->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return nullptr;
  ManagedObjectLease lease;
  if (talos_rt_managed_object_acquire(managed.getLane(), handle->dynamicObject,
                                      TALOS_RT_MANAGED_CLASS,
                                      &lease) != TALOS_RT_OK ||
      talos_rt_v1_object_id(handle->dynamicObject) != handle->dynamicIdentity)
    return nullptr;
  const auto *descriptor =
      talos_rt_managed_object_class_descriptor(handle->dynamicObject);
  talos_rt_design_cursor_v1 typespec{};
  if (!descriptor || talos_rt_cached_vpi_class_typespec(
                         handle->owner->context, descriptor->class_id,
                         &typespec) != TALOS_RT_OK)
    return nullptr;
  return makeHandle(handle->owner, typespec, vpiClassTypespec);
}

namespace {

// Resolve the effective mailbox element type through the allocated class's
// canonical Extends chain. Display names and private payload fields do not
// participate in VPI type identity.
bool mailboxElementSemantic(__vpiHandle *source,
                            talos_rt_design_cursor_v1 &element,
                            talos_rt_design_cursor_v1 &mailboxType) {
  mailboxType = {};
  talos_rt_design_cursor_v1 semantic = source->semanticCursor;
  talos_rt_design_cursor_v1 typespec = source->cursor;
  TALOS_RT_TRY {
    std::set<uint64_t> visited;
    for (;;) {
      if (!semantic.offset &&
          talos_rt_cached_design_semantic_root(source->owner->context, typespec,
                                               &semantic) != TALOS_RT_OK)
        break;
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, semantic, info))
        return false;
      if (info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX &&
          semanticElement(source, semantic, element)) {
        // Legacy images can omit the canonical map; scalar snapshots remain
        // available, while aggregates require the exact layout binding.
        (void)talos_rt_cached_vpi_semantic_class_typespec(
            source->owner->context, semantic, &mailboxType);
        return true;
      }
      if (info.kind != TALOS_RT_DESIGN_SEMANTIC_CLASS ||
          !visited.insert(typespec.offset).second)
        break;
      VPIRelationRange base{};
      uint32_t type = 0;
      bool statement = false;
      if (talos_rt_cached_vpi_relation_range(source->owner->context, typespec,
                                             vpiExtends, false,
                                             &base) != TALOS_RT_OK ||
          base.count != 1 ||
          talos_rt_cached_vpi_relation_target(source->owner->context,
                                              base.first, &typespec, &type,
                                              &statement) != TALOS_RT_OK ||
          type != vpiClassTypespec || statement)
        break;
      semantic = {};
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not resolve mailbox message type",
             vpiSystem);
    return false;
  }
  setError(source->owner, "mailbox message type metadata is unavailable",
           vpiNotice);
  return false;
}

} // namespace

vpiHandle
vpi::makeSnapshotHandle(VPIState *state, talos_rt_design_cursor_v1 source,
                        std::shared_ptr<const VPISnapshotValue> value) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::SnapshotValue;
    handle->cursor = source;
    handle->semanticCursor = value->semantic;
    handle->exactVpiType = value->exactType;
    handle->snapshot = std::move(value);
    handle->suppressSemanticDimension = handle->snapshot->bitSelection;
    // A copied aggregate owns its expression/member inventory independently
    // of class referents. Keep nested weak-reference nodes traversable after
    // collection; reading their reference validates the saved object identity.
    // Standalone class snapshots retain their established dynamic lifetime.
    if (!handle->snapshot->parent) {
      handle->dynamicObject = handle->snapshot->object;
      handle->dynamicIdentity = handle->snapshot->identity;
    }
    handle->logicalProcess = handle->snapshot->logicalProcess;
    handle->hasInfo = true;
    handle->info.kind = TALOS_RT_DESIGN_RECORD_STATIC_OBJECT;
    handle->info.bit_width = handle->snapshot->bitWidth;
    if (handle->dynamicObject) {
      ManagedExecutionScope managed(state->context);
      if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
          !dynamicHandleIsLive(*handle, managed.getLane())) {
        setError(state, "mailbox message references a reclaimed class object");
        return nullptr;
      }
      state->hasDynamicHandles = true;
    }
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI message handle", vpiSystem);
    return nullptr;
  }
}

std::shared_ptr<VPISnapshotValue>
vpi::snapshotMailboxValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                          talos_rt_design_cursor_v1 semantic,
                          const talos_rt_element_type_v1 &element,
                          const uint8_t *bytes, bool variableView) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return {};
  auto value = std::make_shared<VPISnapshotValue>();
  value->semantic = semantic;
  value->bitWidth = element.bit_width;
  const bool fourState = (element.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  const bool classReference = info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE ||
                              info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS;
  bool compatible = false;
  if (classReference) {
    value->exactType = vpiClassVar;
    value->bitWidth = 64;
    compatible =
        element.value_size == 8 &&
        element.bit_width ==
            (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS ? 64u : 0u) &&
        !fourState &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS
             ? element.kind == TALOS_RT_ELEMENT_BITS
         : info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS
             ? element.kind == TALOS_RT_ELEMENT_CLASS_HANDLE
             : element.kind == TALOS_RT_ELEMENT_CONTAINER_HANDLE);
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_STRING) {
    value->isString = true;
    value->bitWidth = 64;
    value->constType = vpiStringConst;
    compatible = element.kind == TALOS_RT_ELEMENT_STRING &&
                 element.value_size == 8 && element.bit_width == 0 &&
                 !fourState;
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_REAL ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_REALTIME ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL) {
    value->constType = vpiRealConst;
    const uint64_t width =
        info.kind == TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL ? 32 : 64;
    compatible = element.kind == TALOS_RT_ELEMENT_REAL &&
                 element.bit_width == width &&
                 element.value_size == width / 8 && !fourState;
  } else {
    switch (info.kind) {
    case TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL:
    case TALOS_RT_DESIGN_SEMANTIC_BIT:
    case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
    case TALOS_RT_DESIGN_SEMANTIC_REG:
    case TALOS_RT_DESIGN_SEMANTIC_BYTE:
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INT:
    case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
    case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
    case TALOS_RT_DESIGN_SEMANTIC_TIME:
    case TALOS_RT_DESIGN_SEMANTIC_ENUM:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT:
    case TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION: {
      value->integral = true;
      value->constType = vpiBinaryConst;
      uint64_t semanticWidth;
      if (talos_rt_cached_design_semantic_bit_width(source->owner->context,
                                                    semantic, &semanticWidth) !=
          TALOS_RT_OK) {
        setError(source->owner, "mailbox message has no fixed semantic width",
                 vpiInternal);
        return {};
      }
      compatible =
          (element.kind == TALOS_RT_ELEMENT_BITS ||
           element.kind == TALOS_RT_ELEMENT_LOGIC) &&
          element.bit_width == semanticWidth &&
          fourState ==
              ((info.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
               (info.flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0);
      break;
    }
    default:
      setError(source->owner,
               "mailbox message aggregate and container snapshots are not yet "
               "available",
               vpiNotice);
      return {};
    }
  }
  if (!compatible || value->bitWidth == 0 ||
      element.value_size < (value->bitWidth - 1) / 8 + 1) {
    setError(source->owner, "mailbox message type does not match its storage",
             vpiInternal);
    return {};
  }
  size_t limbs = 0;
  if (!checkedWordCount(value->bitWidth, 64, limbs)) {
    setError(source->owner, "mailbox message exceeds VPI host capacity",
             vpiSystem);
    return {};
  }
  value->value.assign(limbs, 0);
  value->unknown.assign(limbs, 0);
  const uint64_t planeBytes = (value->bitWidth - 1) / 8 + 1;
  for (uint64_t byte = 0; byte != planeBytes; ++byte) {
    const unsigned shift = static_cast<unsigned>((byte % 8) * 8);
    value->value[byte / 8] |= uint64_t{bytes[byte]} << shift;
    if (fourState)
      value->unknown[byte / 8] |= uint64_t{bytes[element.value_size + byte]}
                                  << shift;
  }
  if (const unsigned tail = value->bitWidth % 64) {
    const uint64_t mask = (uint64_t{1} << tail) - 1;
    value->value.back() &= mask;
    value->unknown.back() &= mask;
  }
  if (value->isString) {
    const uint64_t word = value->value[0];
    char scratch[8]{};
    const char *data = nullptr;
    uint64_t size = 0;
    if (talos_rt_validate_string(source->owner->context, word) != TALOS_RT_OK ||
        talos_rt_v1_string_view(word, scratch, &data, &size) != TALOS_RT_OK ||
        size > std::numeric_limits<size_t>::max() || size > UINT64_MAX / 8) {
      if (variableView) {
        value->readable = false;
        value->sizeKnown = false;
        return value;
      }
      setError(source->owner, "invalid string in mailbox message", vpiInternal);
      return {};
    }
    value->string.assign(data ? data : "", static_cast<size_t>(size));
    value->bitWidth = size * 8;
    // The managed word is no longer needed: the copied bytes carry the value.
    value->value[0] = 0;
  } else if (classReference) {
    VPIClassReference identity;
    const auto status = captureClassReference(source, lane, value->value[0],
                                              semantic, info.kind, identity);
    if (status != TALOS_RT_OK) {
      if (variableView && status != TALOS_RT_OUT_OF_MEMORY) {
        value->readable = false;
        return value;
      }
      setError(source->owner, "invalid class reference in mailbox message",
               status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
      return {};
    }
    value->object = identity.object;
    value->identity = identity.identity;
    value->logicalProcess = identity.logicalProcess;
  }
  return value;
}

namespace {

// Recover the immutable native layout for one semantic node, including nodes
// hidden behind managed container handles. Scalar enum representation is
// deliberately canonicalized by the compiler and does not need a layout row.
bool messageElementDescriptor(__vpiHandle *source,
                              std::optional<VPIValueLayoutOwner> layoutOwner,
                              talos_rt_design_cursor_v1 semantic,
                              talos_rt_element_type_v1 &element) {
  element = {};
  element.version = TALOS_RT_VERSION;
  element.alignment = 1;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return false;
  const bool fourState =
      (info.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE) != 0 &&
      (info.flags & TALOS_RT_DESIGN_SEMANTIC_PROJECTED) == 0;
  uint64_t width = 0;
  if (talos_rt_cached_design_semantic_bit_width(
          source->owner->context, semantic, &width) == TALOS_RT_OK &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_REAL &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_REALTIME) {
    element.kind = fourState ? TALOS_RT_ELEMENT_LOGIC : TALOS_RT_ELEMENT_BITS;
    element.bit_width = width;
    element.value_size = (width - 1) / 8 + 1;
  } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
             info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION) {
    talos_rt_design_cursor_v1 physical{};
    talos_rt_design_type_info_v1 layout{};
    if (!layoutOwner ||
        talos_rt_cached_vpi_value_element_type(source->owner->context,
                                               *layoutOwner, semantic,
                                               &physical) != TALOS_RT_OK ||
        talos_rt_cached_design_type_info(source->owner->context, physical,
                                         &layout) != TALOS_RT_OK ||
        !layout.bit_width || layout.bit_width > UINT64_MAX - 7) {
      setError(source->owner, "mailbox value has no exact storage layout",
               vpiNotice);
      return false;
    }
    element.kind = TALOS_RT_ELEMENT_AGGREGATE;
    element.value_size = (layout.bit_width + 7) / 8;
    element.bit_width = element.value_size * 8;
  } else {
    element.value_size = 8;
    switch (info.kind) {
    case TALOS_RT_DESIGN_SEMANTIC_REAL:
    case TALOS_RT_DESIGN_SEMANTIC_REALTIME:
      element.kind = TALOS_RT_ELEMENT_REAL;
      element.bit_width = 64;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_SHORT_REAL:
      element.kind = TALOS_RT_ELEMENT_REAL;
      element.bit_width = 32;
      element.value_size = 4;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_STRING:
      element.kind = TALOS_RT_ELEMENT_STRING;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_CLASS:
      element.kind = TALOS_RT_ELEMENT_CLASS_HANDLE;
      break;
    case TALOS_RT_DESIGN_SEMANTIC_PROCESS:
      element.kind = TALOS_RT_ELEMENT_BITS;
      element.bit_width = 64;
      break;
    default:
      element.kind = TALOS_RT_ELEMENT_CONTAINER_HANDLE;
      break;
    }
  }
  if (fourState)
    element.flags |= TALOS_RT_ELEMENT_FOUR_STATE;
  return true;
}

struct VPISnapshotRequest {
  std::shared_ptr<VPISnapshotValue> parent;
  size_t ordinal = 0;
  talos_rt_design_cursor_v1 semantic{};
  talos_rt_element_type_v1 element{};
  std::vector<uint8_t> bytes;
  bool variableView = false;
  bool readable = true;
  std::string name;
  bool indexExpression = false;
  std::shared_ptr<VPISnapshotValue> prepared;
};

std::shared_ptr<VPISnapshotValue> snapshotMessageNode(
    __vpiHandle *source, talos_rt_gc_lane_v1 *lane,
    std::optional<VPIValueLayoutOwner> layoutOwner,
    talos_rt_design_cursor_v1 semantic, const talos_rt_element_type_v1 &element,
    const uint8_t *bytes, std::vector<VPISnapshotRequest> &pending,
    std::vector<std::shared_ptr<VPISnapshotValue>> &aggregates,
    bool variableView = false, bool readable = true) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return {};
  const bool array =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
      (variableView && info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY);
  const bool structure =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
      (variableView && info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT);
  const bool dynamic = info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY;
  const bool queue = info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE;
  const bool associative = info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY;
  const bool unionType = info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION ||
                         info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  variableView |= unionType || associative;
  auto variableKind = [&]() -> uint32_t {
    const auto *access = talos::reflection::findVPIIndexedAccess(vpiUnionVar);
    return access ? indexedResultType(
                        source, *access, semantic,
                        info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
                            associative || dynamic || queue,
                        false)
                  : 0;
  };
  if (!array && !structure && !dynamic && !queue && !associative &&
      !unionType) {
    auto value = readable ? snapshotMailboxValue(source, lane, semantic,
                                                 element, bytes, variableView)
                          : std::make_shared<VPISnapshotValue>();
    if (!value)
      return {};
    value->semantic = semantic;
    value->variableView = variableView;
    value->readable &= readable;
    if (variableView)
      value->exactType = variableKind();
    if (!readable) {
      value->bitWidth =
          element.bit_width ? element.bit_width : element.value_size * 8;
      value->integral = (element.kind == TALOS_RT_ELEMENT_BITS ||
                         element.kind == TALOS_RT_ELEMENT_LOGIC) &&
                        info.kind != TALOS_RT_DESIGN_SEMANTIC_PROCESS;
      value->sizeKnown = info.kind != TALOS_RT_DESIGN_SEMANTIC_STRING;
    }
    return value;
  }
  const bool packed = info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
                      info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
                      info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION;
  auto value = packed && readable
                   ? snapshotMailboxValue(source, lane, semantic, element,
                                          bytes, variableView)
                   : std::make_shared<VPISnapshotValue>();
  if (!value)
    return {};
  value->semantic = semantic;
  value->variableView = variableView;
  value->readable = readable;
  value->exactType = variableView ? variableKind() : vpiOperation;
  value->array = array || dynamic || queue || associative;
  value->associative = associative;
  if (variableView) {
    value->sizeKnown = true;
    if (packed && !readable) {
      value->bitWidth = element.bit_width;
      value->integral = true;
    }
  } else {
    value->opType = vpiAssignmentPatternOp;
    aggregates.push_back(value);
  }
  auto append = [&](talos_rt_design_cursor_v1 childSemantic,
                    const talos_rt_element_type_v1 &childElement,
                    const uint8_t *childBytes, bool childReadable = true,
                    std::string childName = {}) {
    const uint64_t planes =
        (childElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
    if (!childElement.value_size ||
        childElement.value_size > SIZE_MAX / planes) {
      setError(source->owner, "mailbox child exceeds host capacity", vpiSystem);
      return false;
    }
    VPISnapshotRequest request;
    request.parent = value;
    request.ordinal = value->children.size();
    request.semantic = childSemantic;
    request.element = childElement;
    request.variableView = variableView;
    request.readable = readable && childReadable;
    request.name = std::move(childName);
    request.bytes.assign(childBytes,
                         childBytes + childElement.value_size * planes);
    value->children.emplace_back();
    pending.push_back(std::move(request));
    return true;
  };
  if (dynamic || queue || associative) {
    if (element.kind != TALOS_RT_ELEMENT_CONTAINER_HANDLE ||
        element.value_size != 8 || element.bit_width != 0 ||
        (element.flags & TALOS_RT_ELEMENT_FOUR_STATE)) {
      setError(source->owner, "container message does not match its storage",
               vpiInternal);
      return {};
    }
    talos_rt_managed_word_v1 word = 0;
    std::memcpy(&word, bytes, sizeof(word));
    if (!readable) {
      value->sizeKnown = false;
      return value;
    }
    if (!word)
      return value;
    auto *object = talos_rt_object_from_managed_word(word);
    {
      ManagedObjectLease lease;
      if (word != talos_rt_managed_word_from_object(object) ||
          talos_rt_managed_object_acquire(lane, object,
                                          TALOS_RT_MANAGED_CONTAINER,
                                          &lease) != TALOS_RT_OK) {
        if (variableView) {
          value->readable = value->sizeKnown = false;
          return value;
        }
        setError(source->owner, "invalid container in mailbox message",
                 vpiInternal);
        return {};
      }
    }
    if (associative) {
      VPIAssocSnapshot copied;
      const auto status = talos_rt_assoc_snapshot(object, &copied);
      if (status != TALOS_RT_OK || !copied.element) {
        if (variableView && status != TALOS_RT_OUT_OF_MEMORY &&
            status != TALOS_RT_OUT_OF_RESOURCES) {
          value->readable = value->sizeKnown = false;
          return value;
        }
        setError(source->owner, "could not snapshot associative mailbox value",
                 status == TALOS_RT_OUT_OF_MEMORY ||
                         status == TALOS_RT_OUT_OF_RESOURCES
                     ? vpiSystem
                     : vpiInternal);
        return {};
      }
      talos_rt_design_cursor_v1 childSemantic{}, keySemantic{};
      if (!semanticElement(source, semantic, childSemantic))
        return {};
      const bool wildcard = copied.keyKind == TALOS_RT_ASSOC_KEY_WILDCARD;
      talos_rt_element_type_v1 keyElement{};
      if (wildcard) {
        talos_rt_design_semantic_type_edge_v1 keyEdge{};
        talos_rt_design_semantic_type_info_v1 keyInfo{};
        if (info.edge_count != 2 ||
            !semanticEdge(source, semantic, 0, keyEdge) ||
            !semanticTypeInfo(source, keyEdge.child, keyInfo) ||
            keyInfo.kind != TALOS_RT_DESIGN_SEMANTIC_UNTYPED) {
          setError(source->owner, "wildcard index has a declared key type",
                   vpiInternal);
          return {};
        }
      } else {
        talos_rt_design_semantic_type_edge_v1 keyEdge{};
        if (info.edge_count != 2 || !semanticEdge(source, semantic, 0, keyEdge))
          return {};
        keySemantic = keyEdge.child;
        talos_rt_design_semantic_type_info_v1 keyInfo{};
        if (!semanticTypeInfo(source, keySemantic, keyInfo) ||
            !messageElementDescriptor(source, layoutOwner, keySemantic,
                                      keyElement))
          return {};
        bool matches = false;
        switch (copied.keyKind) {
        case TALOS_RT_ASSOC_KEY_SIGNED:
        case TALOS_RT_ASSOC_KEY_UNSIGNED:
          matches = (keyElement.kind == TALOS_RT_ELEMENT_BITS ||
                     keyElement.kind == TALOS_RT_ELEMENT_LOGIC) &&
                    keyElement.bit_width == copied.keyWidth &&
                    ((keyInfo.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) != 0) ==
                        (copied.keyKind == TALOS_RT_ASSOC_KEY_SIGNED);
          break;
        case TALOS_RT_ASSOC_KEY_STRING:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_STRING;
          break;
        case TALOS_RT_ASSOC_KEY_CLASS:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS;
          break;
        case TALOS_RT_ASSOC_KEY_PROCESS:
          matches = keyInfo.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS;
          break;
        case TALOS_RT_ASSOC_KEY_ELEMENT:
          matches =
              copied.keyElement && keyElement.kind == copied.keyElement->kind &&
              keyElement.bit_width == copied.keyElement->bit_width &&
              keyElement.value_size == copied.keyElement->value_size &&
              (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ==
                  (copied.keyElement->flags & TALOS_RT_ELEMENT_FOUR_STATE);
          break;
        }
        if (!matches) {
          setError(source->owner,
                   "associative index does not match its declared type",
                   vpiInternal);
          return {};
        }
      }
      value->children.reserve(copied.entries.size());
      value->indices.reserve(copied.entries.size());
      for (auto &entry : copied.entries) {
        if (!append(childSemantic, *copied.element, entry.value.data()))
          return {};
        VPISnapshotRequest key;
        key.parent = value;
        key.ordinal = value->indices.size();
        key.semantic = keySemantic;
        key.element = keyElement;
        key.indexExpression = true;
        if (wildcard) {
          if (!entry.keyWidth || entry.keyWidth > SIZE_MAX - 63 ||
              entry.key.size() != (entry.keyWidth + 7) / 8) {
            setError(source->owner, "invalid wildcard index storage",
                     vpiInternal);
            return {};
          }
          key.prepared = std::make_shared<VPISnapshotValue>();
          auto &literal = *key.prepared;
          literal.unsignedIndex = literal.integral = true;
          literal.constType = vpiBinaryConst;
          literal.bitWidth = entry.keyWidth;
          literal.value.assign((entry.keyWidth + 63) / 64, 0);
          literal.unknown.assign(literal.value.size(), 0);
          for (size_t byte = 0; byte != entry.key.size(); ++byte)
            literal.value[byte / 8] |= uint64_t{entry.key[byte]}
                                       << ((byte % 8) * 8);
        } else {
          const uint64_t planes =
              (keyElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
          if (!keyElement.value_size ||
              keyElement.value_size > SIZE_MAX / planes)
            return {};
          const bool integralKey =
              copied.keyKind == TALOS_RT_ASSOC_KEY_SIGNED ||
              copied.keyKind == TALOS_RT_ASSOC_KEY_UNSIGNED;
          if (entry.key.size() !=
              keyElement.value_size * (integralKey ? 1 : planes)) {
            setError(source->owner, "invalid associative index storage",
                     vpiInternal);
            return {};
          }
          key.bytes = std::move(entry.key);
          // Indices containing X/Z are never stored. A declared four-state
          // packed key therefore has a known-zero unknown plane here.
          key.bytes.resize(keyElement.value_size * planes, 0);
        }
        value->indices.emplace_back();
        pending.push_back(std::move(key));
      }
      return value;
    }
    uint32_t kind = 0;
    const talos_rt_element_type_v1 *childElement = nullptr;
    std::vector<uint8_t> contents;
    const auto status =
        talos_rt_container_snapshot(object, &kind, &childElement, contents);
    talos_rt_design_cursor_v1 childSemantic{};
    if (status != TALOS_RT_OK || !childElement ||
        kind != (dynamic ? TALOS_RT_CONTAINER_DYNAMIC_ARRAY
                         : TALOS_RT_CONTAINER_QUEUE) ||
        !semanticElement(source, semantic, childSemantic)) {
      if (variableView && status != TALOS_RT_OUT_OF_MEMORY) {
        value->readable = value->sizeKnown = false;
        return value;
      }
      setError(source->owner, "could not snapshot mailbox container value",
               status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
      return {};
    }
    const uint64_t planes =
        (childElement->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
    if (!childElement->value_size ||
        childElement->value_size > SIZE_MAX / planes ||
        contents.size() % (childElement->value_size * planes)) {
      setError(source->owner, "invalid container message storage", vpiInternal);
      return {};
    }
    const size_t stride = childElement->value_size * planes;
    if (static_cast<uint64_t>(contents.size() / stride) > INT64_MAX) {
      setError(source->owner, "container snapshot exceeds index capacity",
               vpiSystem);
      return {};
    }
    value->arrayRight = static_cast<int64_t>(contents.size() / stride) - 1;
    value->children.reserve(contents.size() / stride);
    for (size_t offset = 0; offset < contents.size(); offset += stride)
      if (!append(childSemantic, *childElement, contents.data() + offset))
        return {};
    return value;
  }
  talos_rt_design_cursor_v1 physical{};
  talos_rt_design_type_info_v1 layout{};
  if (!layoutOwner ||
      talos_rt_cached_vpi_value_element_type(source->owner->context,
                                             *layoutOwner, semantic,
                                             &physical) != TALOS_RT_OK ||
      talos_rt_cached_design_type_info(source->owner->context, physical,
                                       &layout) != TALOS_RT_OK) {
    setError(source->owner, "mailbox aggregate has no exact storage layout",
             vpiNotice);
    return {};
  }
  const bool fourState = (element.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
  if (!layout.bit_width || layout.bit_width > UINT64_MAX - 7 ||
      (packed ? element.kind !=
                    (fourState ? TALOS_RT_ELEMENT_LOGIC : TALOS_RT_ELEMENT_BITS)
              : element.kind != TALOS_RT_ELEMENT_AGGREGATE) ||
      element.value_size != (layout.bit_width + 7) / 8 ||
      element.bit_width !=
          (packed ? layout.bit_width : element.value_size * 8) ||
      fourState != ((layout.flags & TALOS_RT_DESIGN_TYPE_FOUR_STATE) != 0)) {
    setError(source->owner, "aggregate message does not match its storage",
             vpiInternal);
    return {};
  }
  uint64_t count = layout.child_count;
  if (unionType && (info.flags & TALOS_RT_DESIGN_SEMANTIC_TAGGED)) {
    value->tagged = true;
    bool known = readable && layout.tag_bits <= 64 &&
                 layout.tag_bits <= layout.bit_width;
    uint64_t tag = 0;
    if (known)
      for (uint64_t bit = 0; bit != layout.tag_bits; ++bit) {
        const uint64_t at = layout.bit_width - layout.tag_bits + bit;
        known &= !fourState ||
                 !((bytes[element.value_size + at / 8] >> (at % 8)) & 1);
        tag |= uint64_t{(bytes[at / 8] >> (at % 8)) & 1u} << bit;
      }
    if (known && (packed ? tag < count : tag > 0 && tag <= count))
      value->activeMember = static_cast<int64_t>(packed ? tag : tag - 1);
    if (value->activeMember >= 0) {
      talos_rt_design_semantic_type_edge_v1 active{};
      if (!semanticEdge(source, semantic, value->activeMember, active))
        return {};
      value->tagName.assign(reinterpret_cast<const char *>(active.name),
                            active.name_size);
    }
  }
  uint64_t stride = 0;
  talos_rt_design_cursor_v1 arraySemantic{};
  if (array) {
    talos_rt_design_type_info_v1 child{};
    if (!semanticElement(source, semantic, arraySemantic) ||
        talos_rt_cached_design_type_info(source->owner->context,
                                         layout.element_type,
                                         &child) != TALOS_RT_OK ||
        !child.bit_width) {
      setError(source->owner, "invalid array message layout", vpiInternal);
      return {};
    }
    count = layout.range_left >= layout.range_right
                ? static_cast<uint64_t>(layout.range_left) -
                      static_cast<uint64_t>(layout.range_right) + 1
                : static_cast<uint64_t>(layout.range_right) -
                      static_cast<uint64_t>(layout.range_left) + 1;
    stride = layout.bit_width / count;
    value->arrayLeft = layout.range_left;
    value->arrayRight = layout.range_right;
  }
  if (count > SIZE_MAX) {
    setError(source->owner, "mailbox aggregate exceeds host capacity",
             vpiSystem);
    return {};
  }
  value->children.reserve(static_cast<size_t>(count));
  for (uint64_t index = 0; index != count; ++index) {
    talos_rt_design_cursor_v1 childSemantic = arraySemantic;
    uint64_t offset = (packed && array ? count - index - 1 : index) * stride;
    std::string childName;
    if (structure || unionType) {
      talos_rt_design_cursor_v1 field{};
      talos_rt_design_type_info_v1 fieldInfo{};
      talos_rt_design_semantic_type_edge_v1 edge{};
      if (talos_rt_cached_design_type_child(source->owner->context, physical,
                                            index, &field) != TALOS_RT_OK ||
          talos_rt_cached_design_type_info(source->owner->context, field,
                                           &fieldInfo) != TALOS_RT_OK ||
          !semanticEdge(source, semantic, index, edge)) {
        setError(source->owner, "invalid struct message layout", vpiInternal);
        return {};
      }
      childSemantic = edge.child;
      childName.assign(reinterpret_cast<const char *>(edge.name),
                       edge.name_size);
      offset = fieldInfo.packed_offset;
      talos_rt_design_semantic_type_info_v1 childInfo{};
      if (!semanticTypeInfo(source, childSemantic, childInfo))
        return {};
      // A void tag names a variant containing no value (7.3.2). Its declaration
      // remains in TypespecMember; there is no VPI variable kind for void.
      if (childInfo.kind == TALOS_RT_DESIGN_SEMANTIC_VOID)
        continue;
    }
    talos_rt_element_type_v1 childElement{};
    if (!messageElementDescriptor(source, layoutOwner, childSemantic,
                                  childElement))
      return {};
    const bool childFour =
        (childElement.flags & TALOS_RT_ELEMENT_FOUR_STATE) != 0;
    const uint64_t childWidth = childElement.value_size * 8;
    // Field/element storage may end within its final byte (e.g. logic[2:0]);
    // copy only its semantic bits and leave the padding canonical zero.
    uint64_t copiedWidth =
        childElement.bit_width ? childElement.bit_width : childWidth;
    if (childElement.kind == TALOS_RT_ELEMENT_AGGREGATE) {
      talos_rt_design_cursor_v1 childPhysical{};
      talos_rt_design_type_info_v1 childLayout{};
      if (!layoutOwner ||
          talos_rt_cached_vpi_value_element_type(
              source->owner->context, *layoutOwner, childSemantic,
              &childPhysical) != TALOS_RT_OK ||
          talos_rt_cached_design_type_info(source->owner->context,
                                           childPhysical,
                                           &childLayout) != TALOS_RT_OK)
        return {};
      copiedWidth = childLayout.bit_width;
    }
    if (offset > layout.bit_width || copiedWidth > layout.bit_width - offset ||
        childElement.value_size > SIZE_MAX / (childFour ? 2 : 1)) {
      setError(source->owner, "mailbox field exceeds its aggregate storage",
               vpiInternal);
      return {};
    }
    std::vector<uint8_t> copied(
        static_cast<size_t>(childElement.value_size * (childFour ? 2 : 1)), 0);
    for (uint64_t bit = 0; bit != copiedWidth; ++bit) {
      const uint64_t at = offset + bit;
      if ((bytes[at / 8] >> (at % 8)) & 1)
        copied[bit / 8] |= uint8_t{1} << (bit % 8);
      if (childFour && fourState &&
          ((bytes[element.value_size + at / 8] >> (at % 8)) & 1))
        copied[childElement.value_size + bit / 8] |= uint8_t{1} << (bit % 8);
    }
    const bool childReadable =
        !value->tagged || value->activeMember == static_cast<int64_t>(index);
    if (!append(childSemantic, childElement, copied.data(), childReadable,
                std::move(childName)))
      return {};
  }
  return value;
}

std::shared_ptr<const VPISnapshotValue>
snapshotMessageValue(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     std::optional<VPIValueLayoutOwner> layoutOwner,
                     talos_rt_design_cursor_v1 semantic,
                     const talos_rt_element_type_v1 &element,
                     const uint8_t *bytes) {
  // Child semantic graphs are validated DAGs. An explicit work stack avoids
  // imposing a new source nesting limit or consuming the C++ call stack.
  std::vector<VPISnapshotRequest> pending;
  std::vector<std::shared_ptr<VPISnapshotValue>> aggregates;
  auto arena =
      std::make_shared<std::vector<std::shared_ptr<const VPISnapshotValue>>>();
  auto result = snapshotMessageNode(source, lane, layoutOwner, semantic,
                                    element, bytes, pending, aggregates);
  if (!result)
    return {};
  arena->push_back(result);
  while (!pending.empty()) {
    auto request = std::move(pending.back());
    pending.pop_back();
    auto child = request.prepared
                     ? std::move(request.prepared)
                     : snapshotMessageNode(
                           source, lane, layoutOwner, request.semantic,
                           request.element, request.bytes.data(), pending,
                           aggregates, request.variableView, request.readable);
    if (!child)
      return {};
    child->parent = request.parent.get();
    child->parentOrdinal = request.ordinal;
    child->indexExpression = request.indexExpression;
    if (request.parent->array && request.parent->integral && !child->array &&
        child->bitWidth == 1) {
      talos_rt_design_semantic_type_info_v1 childType{};
      if (!semanticTypeInfo(source, child->semantic, childType))
        return {};
      const bool scalarBit = childType.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
                             childType.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
                             childType.kind == TALOS_RT_DESIGN_SEMANTIC_REG;
      if (scalarBit &&
          (childType.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0) {
        const auto *access =
            talos::reflection::findVPIIndexedAccess(request.parent->exactType);
        if (!access)
          return {};
        child->exactType = access->terminalResult;
        child->bitSelection = true;
        child->bitIndex =
            request.parent->arrayLeft >= request.parent->arrayRight
                ? request.parent->arrayLeft -
                      static_cast<int64_t>(request.ordinal)
                : request.parent->arrayLeft +
                      static_cast<int64_t>(request.ordinal);
      }
    }
    if (!request.name.empty())
      child->name = std::move(request.name);
    (request.indexExpression ? request.parent->indices
                             : request.parent->children)[request.ordinal] =
        child.get();
    arena->push_back(std::move(child));
  }
  // Parents were created before their descendants. Source expression size
  // excludes native padding and counts each copied value in its own width.
  for (auto it = aggregates.rbegin(); it != aggregates.rend(); ++it) {
    for (const auto &child : (*it)->children) {
      if (!child->sizeKnown)
        (*it)->sizeKnown = false;
      if (child->bitWidth > UINT64_MAX - (*it)->bitWidth) {
        setError(source->owner, "mailbox expression exceeds VPI size capacity",
                 vpiSystem);
        return {};
      }
      (*it)->bitWidth += child->bitWidth;
    }
  }
  // Aliasing pointers keep the flat arena alive for any scanned descendant.
  // Destroying it releases nodes independently rather than recursing through
  // arbitrarily nested source aggregates.
  return std::shared_ptr<const VPISnapshotValue>(arena, result.get());
}

bool snapshotPackedPrefix(__vpiHandle *source, const VPISnapshotValue &value) {
  if (value.array)
    return value.integral;
  if (value.exactType != vpiBitVar && value.exactType != vpiReg)
    return false;
  talos_rt_design_semantic_type_info_v1 info{};
  return semanticTypeInfo(source, value.semantic, info) &&
         (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
}

} // namespace

const VPISnapshotValue *
vpi::snapshotParentValue(__vpiHandle *source, const VPISnapshotValue &value) {
  const auto *parent = value.parent;
  if (!parent || value.indexExpression)
    return nullptr;
  auto aggregate = [](const VPISnapshotValue *node) {
    return node &&
           (node->exactType == vpiStructVar || node->exactType == vpiUnionVar ||
            node->exactType == vpiClassVar);
  };
  // IEEE37.17d26: prefer an aggregate or a named member prefix. Otherwise
  // cross consecutive dimensions to the largest containing packed/unpacked
  // array, stopping at the boundary between the two categories.
  if (aggregate(parent) || (!parent->name.empty() && aggregate(parent->parent)))
    return parent;
  const bool packed = snapshotPackedPrefix(source, *parent);
  if (!packed && !parent->array)
    return nullptr;
  while (parent->parent && !aggregate(parent->parent)) {
    const auto *next = parent->parent;
    if (snapshotPackedPrefix(source, *next) != packed ||
        (!packed && !next->array))
      break;
    parent = next;
    if (!parent->name.empty() && aggregate(parent->parent))
      break;
  }
  return parent;
}

bool vpi::snapshotArraySize(__vpiHandle *source, uint64_t &size) {
  size = 0;
  TALOS_RT_TRY {
    std::vector<const VPISnapshotValue *> pending{source->snapshot.get()};
    while (!pending.empty()) {
      const auto *node = pending.back();
      pending.pop_back();
      if (node->exactType != vpiRegArray || !node->array) {
        ++size;
        continue;
      }
      if (!node->sizeKnown) {
        setError(source->owner, "copied array has no known element count",
                 vpiNotice);
        return false;
      }
      pending.insert(pending.end(), node->children.begin(),
                     node->children.end());
    }
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not count copied array elements", vpiSystem);
    return false;
  }
}

vpiHandle vpi::snapshotChildren(__vpiHandle *source, PLI_INT32 selector) {
  if (source->snapshot->children.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->snapshotIterator = true;
    iterator->cursor = source->cursor;
    iterator->snapshotItems.reserve(source->snapshot->children.size());
    const auto *edge = talos::reflection::findVPITraversal(
        source->snapshot->exactType, selector,
        talos::reflection::VPITraversalMode::Iterate);
    if (!edge)
      return nullptr;
    const bool flatten = source->snapshot->exactType == vpiRegArray &&
                         (selector == vpiReg || selector == vpiMemoryWord);
    struct Frame {
      const VPISnapshotValue *node;
      size_t next = 0;
    };
    std::vector<Frame> pending{{source->snapshot.get()}};
    while (!pending.empty()) {
      auto &frame = pending.back();
      if (frame.next == frame.node->children.size()) {
        pending.pop_back();
        continue;
      }
      const auto *child = frame.node->children[frame.next++];
      if (flatten && child->exactType == vpiRegArray && child->array) {
        pending.push_back({child});
        continue;
      }
      if (talos::reflection::vpiObjectSetContains(edge->targets,
                                                  child->exactType))
        iterator->snapshotItems.emplace_back(source->snapshot, child);
    }
    if (iterator->snapshotItems.empty())
      return nullptr;
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate snapshot operand iterator",
             vpiSystem);
    return nullptr;
  }
}

namespace {

// A physical box type cannot distinguish source types such as int and
// bit [31:0]. Use the exact immutable descriptor bound when the box was made.
std::shared_ptr<const VPISnapshotValue>
snapshotBoxedMessage(__vpiHandle *source, talos_rt_gc_lane_v1 *lane,
                     const uint8_t *bytes) {
  talos_rt_managed_word_v1 word = 0;
  std::memcpy(&word, bytes, sizeof(word));
  auto *box = talos_rt_object_from_managed_word(word);
  {
    ManagedObjectLease lease;
    if (!word || !box || word != talos_rt_managed_word_from_object(box) ||
        talos_rt_managed_object_acquire(lane, box, TALOS_RT_MANAGED_CONTAINER,
                                        &lease) != TALOS_RT_OK) {
      setError(source->owner, "invalid box in untyped mailbox", vpiInternal);
      return {};
    }
  }
  uint64_t typeID = 0;
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> contents;
  const auto status = talos_rt_box_snapshot(box, &typeID, &element, contents);
  if (status != TALOS_RT_OK || !element) {
    setError(source->owner, "could not snapshot untyped mailbox message",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return {};
  }
  if (!typeID) {
    setError(source->owner, "boxed message has no source type metadata",
             vpiNotice);
    return {};
  }
  VPIBoxTypeBinding binding;
  if (talos_rt_cached_vpi_box_type(source->owner->context, typeID, &binding) !=
      TALOS_RT_OK) {
    setError(source->owner, "invalid boxed message type metadata", vpiInternal);
    return {};
  }
  const size_t planes = (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
  if (!element->value_size || element->value_size > SIZE_MAX / planes ||
      contents.size() != element->value_size * planes) {
    setError(source->owner, "invalid boxed message snapshot storage",
             vpiInternal);
    return {};
  }
  return snapshotMessageValue(source, lane, binding.layout, binding.semantic,
                              *element, contents.data());
}

} // namespace

vpiHandle vpi::classMessages(__vpiHandle *source) {
  if (!source->dynamicObject)
    return nullptr;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "VPI mailbox query cannot enter GC scope",
             vpiInternal);
    return nullptr;
  }
  {
    ManagedObjectLease lease;
    if (talos_rt_managed_object_acquire(
            managed.getLane(), source->dynamicObject, TALOS_RT_MANAGED_INVALID,
            &lease) != TALOS_RT_OK ||
        talos_rt_v1_object_id(source->dynamicObject) !=
            source->dynamicIdentity) {
      setError(source->owner, "invalid or reclaimed VPI mailbox handle");
      return nullptr;
    }
    if (talos_rt_builtin_class_kind(lease) != BuiltinClassKind::Mailbox)
      return nullptr;
  }
  talos_rt_design_cursor_v1 semantic{}, mailboxType{};
  if (!mailboxElementSemantic(source, semantic, mailboxType))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return nullptr;
  const bool untyped = info.kind == TALOS_RT_DESIGN_SEMANTIC_UNTYPED;
  std::optional<VPIValueLayoutOwner> layoutOwner;
  if (mailboxType.offset) {
    VPIValueLayoutOwner resolved;
    if (talos_rt_cached_vpi_value_layout_owner(
            source->owner->context, mailboxType, &resolved) != TALOS_RT_OK) {
      setError(source->owner, "invalid mailbox layout owner", vpiInternal);
      return nullptr;
    }
    layoutOwner = resolved;
  }
  const talos_rt_element_type_v1 *element = nullptr;
  std::vector<uint8_t> bytes;
  const auto status =
      talos_rt_mailbox_snapshot(source->dynamicObject, &element, bytes);
  if (status != TALOS_RT_OK || !element) {
    setError(source->owner, "could not snapshot VPI mailbox messages",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  if (bytes.empty())
    return nullptr;
  if (untyped && (element->kind != TALOS_RT_ELEMENT_CONTAINER_HANDLE ||
                  element->value_size != sizeof(talos_rt_managed_word_v1) ||
                  element->bit_width != 0 ||
                  (element->flags & TALOS_RT_ELEMENT_FOUR_STATE))) {
    setError(source->owner, "untyped mailbox has invalid box storage",
             vpiInternal);
    return nullptr;
  }
  const uint64_t planes =
      (element->flags & TALOS_RT_ELEMENT_FOUR_STATE) ? 2 : 1;
  if (element->value_size == 0 || element->value_size > UINT64_MAX / planes ||
      bytes.size() % (element->value_size * planes) != 0) {
    setError(source->owner, "invalid mailbox snapshot storage", vpiInternal);
    return nullptr;
  }
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiMessages;
    iterator->snapshotIterator = true;
    iterator->cursor = source->cursor;
    copyUseRecipe(*iterator, *source);
    const size_t stride = static_cast<size_t>(element->value_size * planes);
    iterator->snapshotItems.reserve(bytes.size() / stride);
    for (size_t offset = 0; offset != bytes.size(); offset += stride) {
      auto value =
          untyped
              ? snapshotBoxedMessage(source, managed.getLane(),
                                     bytes.data() + offset)
              : snapshotMessageValue(source, managed.getLane(), layoutOwner,
                                     semantic, *element, bytes.data() + offset);
      if (!value)
        return nullptr;
      iterator->snapshotItems.push_back(std::move(value));
    }
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI mailbox snapshot",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle vpi::makeReceiverHandle(__vpiHandle *source) {
  vpiHandle result = classObjectTypespec(source);
  if (auto *handle = result ? findHandle(result) : nullptr) {
    handle->form = VPIObjectForm::ClassObject;
    handle->exactVpiType = vpiClassObj;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->allocationScheme = vpiDynamicScheme;
  }
  return result;
}

namespace {

vpiHandle classMemberByName(__vpiHandle *source, std::string_view name) {
  talos_rt_design_cursor_v1 scope = source->cursor;
  std::set<uint64_t> visited;
  constexpr PLI_INT32 selectors[] = {
      vpiVariables,       vpiMethods,    vpiNamedEvent,
      vpiNamedEventArray, vpiConstraint, vpiParameter,
      vpiInternalScope,   vpiTypedef,    vpiClassDefn};
  for (;;) {
    if (!visited.insert(scope.offset).second)
      return nullptr;
    bool isProtected = false;
    if (!fixedProtectionFor(source->owner, scope, isProtected) || isProtected)
      return nullptr;
    for (PLI_INT32 selector : selectors) {
      VPIRelationRange range{};
      if (talos_rt_cached_vpi_relation_range(source->owner->context, scope,
                                             selector, true,
                                             &range) != TALOS_RT_OK)
        continue;
      for (uint64_t index = 0; index != range.count; ++index) {
        talos_rt_design_cursor_v1 target{};
        uint32_t type = 0;
        bool statement = false;
        const uint8_t *data = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_vpi_relation_target(
                source->owner->context, range.first + index, &target, &type,
                &statement) != TALOS_RT_OK ||
            talos_rt_cached_design_name(source->owner->context, target, &data,
                                        &size) != TALOS_RT_OK)
          return nullptr;
        std::string_view qualified(reinterpret_cast<const char *>(data), size);
        // Match the declaration name, using the same qualification convention
        // as vpiName. Traversal supplies ownership; names never infer edges.
        size_t separator = qualified.find_last_of(".:");
        std::string_view local = separator == std::string_view::npos
                                     ? qualified
                                     : qualified.substr(separator + 1);
        VPIClassMemberBinding member{};
        if (talos_rt_cached_vpi_class_member(source->owner->context, target,
                                             &member) == TALOS_RT_OK)
          local = std::string_view(reinterpret_cast<const char *>(member.name),
                                   member.nameSize);
        if (local == name)
          return makeRelatedHandle(source, target, type, statement);
      }
    }
    VPIRelationRange base{};
    if (talos_rt_cached_vpi_relation_range(source->owner->context, scope,
                                           vpiExtends, false,
                                           &base) != TALOS_RT_OK)
      return nullptr;
    uint32_t type = 0;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_target(source->owner->context, base.first,
                                            &scope, &type,
                                            &statement) != TALOS_RT_OK ||
        type != vpiClassTypespec || statement)
      return nullptr;
  }
}

} // namespace

vpiHandle vpi::classPathByName(__vpiHandle *source, std::string_view path) {
  if (!source || path.empty() ||
      !allowProtectedSource(source, "class member lookup"))
    return nullptr;
  VPIState *state = source->owner;
  vpiHandle receiver = nullptr;
  vpiHandle result = nullptr;
  TALOS_RT_TRY {
    if (vpiTypeForHandle(source) == vpiClassVar) {
      receiver = makeClassObjectHandle(source);
      if (!receiver)
        return nullptr;
      source = findHandle(receiver);
    }
    uint32_t type = static_cast<uint32_t>(vpiTypeForHandle(source));
    bool escaped = path.front() == '\\';
    size_t end = path.find_first_of(escaped ? " \t\r\n" : ".[");
    size_t begin = escaped ? 1 : 0;
    std::string_view memberName = path.substr(begin, end - begin);
    if (type == vpiFrame)
      result = frameLocalByName(source, memberName);
    else if (type == vpiClassObj || type == vpiClassTypespec ||
             type == vpiClassDefn)
      result = classMemberByName(source, memberName);
    else if (talos::reflection::findVPITraversal(
                 type, vpiMember,
                 talos::reflection::VPITraversalMode::Iterate)) {
      talos_rt_design_cursor_v1 semantic{};
      talos_rt_design_semantic_type_info_v1 info{};
      if (semanticCursorFor(source, semantic) &&
          semanticTypeInfo(source, semantic, info))
        for (uint32_t index = 0; index != info.edge_count; ++index) {
          talos_rt_design_semantic_type_edge_v1 edge{};
          if (!semanticEdge(source, semantic, index, edge))
            break;
          if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER &&
              std::string_view(reinterpret_cast<const char *>(edge.name),
                               edge.name_size) == memberName) {
            result = handleByAggregateMember(source, index);
            break;
          }
        }
    }
    size_t position = end == std::string_view::npos ? path.size() : end;
    if (escaped)
      while (position < path.size() &&
             std::isspace(static_cast<unsigned char>(path[position])))
        ++position;
    while (result && position < path.size() && path[position] == '[') {
      size_t close = path.find(']', position + 1);
      PLI_INT32 index = 0;
      if (close == std::string_view::npos ||
          !parseHierarchicalIndex(std::string(path), position + 1, close,
                                  index)) {
        source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
        result = nullptr;
        break;
      }
      vpiHandle selected = handleByIndices(result, 1, &index);
      source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
      result = selected;
      position = close + 1;
    }
    if (result && position < path.size()) {
      vpiHandle nested =
          path[position] == '.'
              ? classPathByName(findHandle(result), path.substr(position + 1))
              : nullptr;
      source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
      result = nested;
    }
    if (receiver)
      state->handles.erase(reinterpret_cast<uintptr_t>(receiver));
    return result;
  }
  TALOS_RT_CATCH_ALL {
    state->handles.erase(reinterpret_cast<uintptr_t>(result));
    state->handles.erase(reinterpret_cast<uintptr_t>(receiver));
    setError(state, "could not resolve class member name", vpiSystem);
    return nullptr;
  }
}
