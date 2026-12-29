//===- VPINavigation.cpp - Relations, iterators and handle lookup ---------===//
//
// Semantic relations, use handles, iterators, and
// vpi_handle_by_name/vpi_handle/vpi_iterate/vpi_scan.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "VPIHandleToken.h"
#include "VPITimingCheckAccess.h"
#include "talos/Reflection/VPITimingCheck.h"

#include <new>

using namespace talos::runtime::vpi;

namespace {

bool relationElementSelectorForIteration(uint32_t sourceType,
                                         uint32_t requestedSelector,
                                         uint32_t &storageSelector) {
  const auto *access = talos::reflection::findVPIIndexedAccess(sourceType);
  if (!access || access->accessKind !=
                     talos::reflection::VPIIndexedAccessKind::RelationElement)
    return false;
  if (requestedSelector != access->relationSelector) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, requestedSelector,
        talos::reflection::VPITraversalMode::Iterate);
    if (!edge || edge->order != talos::reflection::VPITraversalOrder::Index ||
        talos::reflection::vpiObjectSets[static_cast<uint16_t>(edge->targets)]
                .kindCount != 1 ||
        !talos::reflection::vpiObjectSetContains(edge->targets,
                                                 access->terminalResult))
      return false;
  }
  storageSelector = access->relationSelector;
  return true;
}

vpiHandle makeSemanticRelation(__vpiHandle *handle, PLI_INT32 selector) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(handle, semantic))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(handle, semantic, info))
    return nullptr;
  uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(handle));

  if ((handle->form == VPIObjectForm::Design ||
       handle->form == VPIObjectForm::Indexed ||
       handle->form == VPIObjectForm::SnapshotValue) &&
      (selector == vpiTypespec || selector == vpiClassTypespec) &&
      (!isTypespecVPIKind(sourceType) || sourceType == vpiTypeParameter)) {
    if (sourceType == vpiRefObj) {
      VPIRelationRange range{};
      talos_rt_design_cursor_v1 actual{};
      uint32_t actualType = 0;
      bool actualStatement = false;
      talos_rt_status status = talos_rt_cached_vpi_relation_range(
          handle->owner->context, handle->cursor, vpiActual, false, &range);
      // Without an actual object it refers to an element or a member of an
      // aggregate, which is a variable.
      if (status != TALOS_RT_EOF &&
          (status != TALOS_RT_OK ||
           talos_rt_cached_vpi_relation_target(
               handle->owner->context, range.first, &actual, &actualType,
               &actualStatement) != TALOS_RT_OK ||
           actualStatement ||
           !talos::runtime::hasRefObjectTypespecActual(actualType)))
        return nullptr;
    }
    const auto *relation = talos::reflection::findVPITraversal(
        sourceType, static_cast<uint32_t>(selector),
        talos::reflection::VPITraversalMode::Handle);
    if (!relation)
      return nullptr;
    // 37.32 detail 1: a class variable outside a lexical class definition
    // denotes its specialization, even when declared through a typedef.
    bool honorAlias =
        !handle->suppressSemanticDimension &&
        (sourceType != vpiClassVar || handle->classDefinitionOrigin);
    uint32_t targetType = info.public_vpi_kind;
    if ((honorAlias && info.alias_object.offset != 0) ||
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
         info.identity_target.offset != 0)) {
      talos_rt_design_cursor_v1 target =
          honorAlias && info.alias_object.offset != 0 ? info.alias_object
                                                      : info.identity_target;
      if (talos_rt_cached_vpi_type(handle->owner->context, target,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
    }
    if (!talos::reflection::vpiObjectSetContains(relation->targets, targetType))
      return nullptr;
    return makeTypespecHandle(handle->owner, handle->cursor, semantic,
                              honorAlias, handle->suppressSemanticDimension);
  }

  if (handle->form == VPIObjectForm::Typespec ||
      (handle->form == VPIObjectForm::Design &&
       isTypespecVPIKind(sourceType))) {
    if (!talos::reflection::findVPITraversal(
            sourceType, static_cast<uint32_t>(selector),
            talos::reflection::VPITraversalMode::Handle))
      return nullptr;
    if (selector == vpiInstance) {
      talos_rt_design_cursor_v1 instance{};
      uint32_t instanceType = 0;
      if (talos_rt_cached_design_parent(handle->owner->context, handle->cursor,
                                        &instance) != TALOS_RT_OK ||
          talos_rt_cached_vpi_type(handle->owner->context, instance,
                                   &instanceType) != TALOS_RT_OK)
        return nullptr;
      const auto *relation = talos::reflection::findVPITraversal(
          sourceType, vpiInstance, talos::reflection::VPITraversalMode::Handle);
      if (!relation || !talos::reflection::vpiObjectSetContains(
                           relation->targets, instanceType))
        return nullptr;
      return makeHandle(handle->owner, instance, instanceType);
    }
    if (selector == vpiClassDefn &&
        info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS &&
        info.identity_target.offset != 0) {
      uint32_t targetType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, info.identity_target,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
      const auto *relation = talos::reflection::findVPITraversal(
          sourceType, vpiClassDefn,
          talos::reflection::VPITraversalMode::Handle);
      if (!relation || !talos::reflection::vpiObjectSetContains(
                           relation->targets, targetType))
        return nullptr;
      return makeHandle(handle->owner, info.identity_target, targetType);
    }
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        info.alias_object.offset != 0) {
      uint32_t targetType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, info.alias_object,
                                   &targetType) != TALOS_RT_OK)
        return nullptr;
      return makeHandle(handle->owner, info.alias_object, targetType);
    }
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        handle->form == VPIObjectForm::Design &&
        info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE &&
        info.identity_target.offset != 0 &&
        info.identity_target.offset != handle->cursor.offset)
      return makeHandle(handle->owner, info.identity_target,
                        vpiInterfaceTypespec);
    if (selector == vpiTypedefAlias && !handle->suppressSemanticAlias &&
        handle->form == VPIObjectForm::Design && info.name_size == 0)
      return makeTypespecHandle(handle->owner, handle->cursor, semantic, false);
    uint32_t wantedRole = 0;
    if (selector == vpiElemTypespec &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_OPEN_ARRAY ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_OPEN_ARRAY))
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT;
    else if (selector == vpiBaseTypespec &&
             info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM)
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ENUM_BASE;
    else if (selector == vpiIndexTypespec &&
             info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_WILDCARD_INDEX) == 0)
      wantedRole = TALOS_RT_DESIGN_SEMANTIC_EDGE_ASSOC_INDEX;
    if (wantedRole != 0) {
      for (uint32_t ordinal = 0; ordinal != info.edge_count; ++ordinal) {
        talos_rt_design_semantic_type_edge_v1 edge{};
        if (!semanticEdge(handle, semantic, ordinal, edge))
          return nullptr;
        if (edge.role == wantedRole)
          return makeTypespecHandle(handle->owner, handle->cursor, edge.child);
      }
      return nullptr;
    }
    if (selector == vpiElemTypespec &&
        isDimensionForTypespec(sourceType, info.kind, info.flags,
                               handle->suppressSemanticDimension) &&
        (info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
         info.kind == TALOS_RT_DESIGN_SEMANTIC_REG))
      return makeTypespecHandle(handle->owner, handle->cursor, semantic, false,
                                true);
    if ((selector == vpiLeftRange || selector == vpiRightRange) &&
        isDimensionForTypespec(sourceType, info.kind, info.flags,
                               handle->suppressSemanticDimension) &&
        !isEmptyDimension(info.kind)) {
      int64_t value =
          selector == vpiLeftRange ? info.range_left : info.range_right;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          semantic, selector == vpiLeftRange ? 0 : 1, vpiConstant, value);
    }
  }

  if (handle->form == VPIObjectForm::Range &&
      (selector == vpiLeftRange || selector == vpiRightRange) &&
      !isEmptyDimension(info.kind)) {
    int64_t value =
        selector == vpiLeftRange ? info.range_left : info.range_right;
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
        semantic, selector == vpiLeftRange ? 0 : 1, vpiConstant, value);
  }

  if (handle->form == VPIObjectForm::TypespecMember &&
      selector == vpiTypespec) {
    talos_rt_design_semantic_type_edge_v1 edge{};
    if (!semanticEdge(handle, semantic, handle->semanticEdge, edge) ||
        edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER)
      return nullptr;
    return makeTypespecHandle(handle->owner, handle->cursor, edge.child);
  }
  return nullptr;
}

} // namespace

void vpi::copyUseRecipe(__vpiHandle &iterator, const __vpiHandle &source) {
  iterator.hasUse = true;
  iterator.useCursor = source.cursor;
  iterator.matchOccurrence = source.matchOccurrence;
  iterator.useType = static_cast<uint32_t>(
      vpiTypeForHandle(const_cast<__vpiHandle *>(&source)));
  iterator.useStatement = source.statement;
  iterator.useSuppressSemanticAlias = source.suppressSemanticAlias;
  iterator.useSuppressSemanticDimension = source.suppressSemanticDimension;
  iterator.useClassDefinitionOrigin = source.classDefinitionOrigin;
  iterator.useProtectedObject = source.protectedObject;
  iterator.dynamicObject = source.dynamicObject;
  iterator.dynamicIdentity = source.dynamicIdentity;
  iterator.logicalProcess = source.logicalProcess;
  iterator.frameActivation = source.frameActivation;
  iterator.localDeclarationID = source.localDeclarationID;
  iterator.expressionFrameActivation = source.expressionFrameActivation;
  iterator.useForm = source.form;
  iterator.snapshot = source.snapshot;
  iterator.useSemanticCursor = source.semanticCursor;
  iterator.useSemanticEdge = source.semanticEdge;
  iterator.useIntegralValue = source.integralValue;
  iterator.useSelectionRootType = source.selectionRootType;
  iterator.useSelectionAccessKind = source.selectionAccessKind;
  iterator.useSelectionBitOffset = source.selectionBitOffset;
  iterator.useAllocationScheme = source.allocationScheme;
  iterator.useSelectionSteps = source.selectionSteps;
}

vpiHandle vpi::makeThreadIterator(__vpiHandle *source, PLI_INT32 selector,
                                  std::vector<uint64_t> processes) {
  if (processes.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->threadIterator = true;
    {
      ContextMutexLock lock(source->owner->context);
      for (uint64_t &process : processes)
        process = sourceThread(source->owner, process);
      std::sort(processes.begin(), processes.end());
      processes.erase(std::unique(processes.begin(), processes.end()),
                      processes.end());
    }
    iterator->threadItems = std::move(processes);
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate VPI thread iterator",
             vpiSystem);
    return nullptr;
  }
}

namespace {

vpiHandle threadChildren(__vpiHandle *source) {
  TALOS_RT_TRY {
    std::vector<uint64_t> children;
    auto *context = source->owner->context;
    {
      ContextMutexLock lock(context);
      const uint64_t parent = source->logicalProcess;
      for (const auto &process : context->scheduledProcesses)
        if (process.instance &&
            sourceThread(source->owner, process.parent) == parent) {
          const uint64_t token =
              TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG | process.token;
          if (sourceThread(source->owner, token) != parent &&
              threadIsLive(source->owner, token))
            children.push_back(token);
        }
      for (const auto &task : context->scheduledDesignTasks)
        if (!task.terminated &&
            sourceThread(source->owner, task.parent) == parent &&
            sourceThread(source->owner, task.id) != parent &&
            threadIsLive(source->owner, task.id))
          children.push_back(task.id);
      if (context->activeLogicalProcessToken &&
          sourceThread(source->owner, context->activeLogicalProcessParent) ==
              parent &&
          sourceThread(source->owner, context->activeLogicalProcessToken) !=
              parent &&
          threadIsLive(source->owner, context->activeLogicalProcessToken))
        children.push_back(context->activeLogicalProcessToken);
    }
    std::sort(children.begin(), children.end());
    children.erase(std::unique(children.begin(), children.end()),
                   children.end());
    return makeThreadIterator(source, vpiThread, std::move(children));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not snapshot VPI child threads", vpiSystem);
    return nullptr;
  }
}

} // namespace

vpiHandle vpi::makeFrameLocalHandle(VPIState *state, uint64_t activation,
                                    const VPIFrameLocalBinding &local) {
  auto result = makeHandle(state, local.declaration);
  if (auto *handle = findHandle(result)) {
    handle->frameActivation = activation;
    handle->localDeclarationID = local.id;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasFrameHandles = true;
  }
  return result;
}

namespace {

vpiHandle frameAutomatics(__vpiHandle *source) {
  auto frame = source->owner->frames.find(source->frameActivation);
  if (frame == source->owner->frames.end())
    return nullptr;
  std::vector<VPIFrameLocalBinding> locals;
  auto status = talos_rt_cached_vpi_frame_locals(
      source->owner->context, frame->second.lexicalCodeUnit,
      frame->second.lexicalScope, locals);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "frame automatic declaration lookup failed",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  if (locals.empty())
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiAutomatics;
    iterator->localIterator = true;
    iterator->localItems = std::move(locals);
    copyUseRecipe(*iterator, *source);
    iterator->allocationScheme = vpiAutomaticScheme;
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate frame automatic iterator",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle classWaitingProcesses(__vpiHandle *source) {
  if (!source->dynamicObject)
    return nullptr;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane()) {
    setError(source->owner, "VPI waiting-process query cannot enter GC scope",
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
      setError(source->owner, "invalid or reclaimed VPI class object handle");
      return nullptr;
    }
    if (talos_rt_builtin_class_kind(lease) == BuiltinClassKind::None)
      return nullptr;
  }
  // The helper acquires its own lease before taking the scheduler lock.
  // Do not carry a managed heap lease into that lock ordering.
  std::vector<uint64_t> processes;
  const auto status = talos_rt_builtin_class_waiters(
      managed.getLane(), source->dynamicObject, processes);
  if (status != TALOS_RT_OK) {
    setError(source->owner, "could not snapshot VPI waiting processes",
             status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
    return nullptr;
  }
  return makeThreadIterator(source, vpiWaitingProcesses, std::move(processes));
}

vpiHandle makeUseHandle(__vpiHandle *iterator) {
  if (iterator->interModPathIterator)
    return makeInterModPathHandle(iterator->owner,
                                  iterator->interModPathEndpoints);
  if (!iterator->hasUse)
    return nullptr;
  if (iterator->useForm == VPIObjectForm::SnapshotValue)
    return makeSnapshotHandle(iterator->owner, iterator->useCursor,
                              iterator->snapshot);
  if (iterator->useForm == VPIObjectForm::Frame)
    return makeFrameHandle(iterator->owner, iterator->frameActivation);
  if (iterator->useForm == VPIObjectForm::Thread)
    return makeThreadHandle(iterator->owner, iterator->logicalProcess);
  auto finish = [&](vpiHandle result) {
    if (result) {
      if (auto *handle = findHandle(result)) {
        handle->dynamicObject = iterator->dynamicObject;
        handle->dynamicIdentity = iterator->dynamicIdentity;
        handle->logicalProcess = iterator->logicalProcess;
        handle->frameActivation = iterator->frameActivation;
        handle->localDeclarationID = iterator->localDeclarationID;
        handle->expressionFrameActivation = iterator->expressionFrameActivation;
        handle->matchOccurrence = iterator->matchOccurrence;
        handle->allocationScheme = iterator->useAllocationScheme;
      }
    }
    return result;
  };
  if (iterator->useForm == VPIObjectForm::ClassObject) {
    // A live class object can exist without a serialized specialization.
    // Recreate its saved receiver recipe; its cursor need not name an image
    // record, and querying image protection would lose that valid identity.
    TALOS_RT_TRY {
      auto handle = std::make_unique<__vpiHandle>();
      handle->owner = iterator->owner;
      handle->form = VPIObjectForm::ClassObject;
      handle->exactVpiType = vpiClassObj;
      handle->cursor = iterator->useCursor;
      handle->semanticCursor = iterator->useSemanticCursor;
      handle->protectedObject = iterator->useProtectedObject;
      handle->dynamicObject = iterator->dynamicObject;
      handle->dynamicIdentity = iterator->dynamicIdentity;
      handle->logicalProcess = iterator->logicalProcess;
      handle->allocationScheme = iterator->useAllocationScheme;
      return keepHandle(iterator->owner, std::move(handle));
    }
    TALOS_RT_CATCH_ALL {
      setError(iterator->owner, "could not copy VPI class object iterator use",
               vpiSystem);
      return nullptr;
    }
  }
  if (iterator->useForm == VPIObjectForm::Design) {
    vpiHandle result =
        makeHandle(iterator->owner, iterator->useCursor, iterator->useType,
                   iterator->useStatement, iterator->useClassDefinitionOrigin);
    if (result) {
      if (__vpiHandle *handle = findHandle(result))
        handle->allocationScheme = iterator->useAllocationScheme;
    }
    return finish(result);
  }
  if (iterator->useForm == VPIObjectForm::Indexed) {
    TALOS_RT_TRY {
      __vpiHandle source;
      source.owner = iterator->owner;
      source.cursor = iterator->useCursor;
      source.statement = iterator->useStatement;
      source.classDefinitionOrigin = iterator->useClassDefinitionOrigin;
      source.dynamicObject = iterator->dynamicObject;
      source.dynamicIdentity = iterator->dynamicIdentity;
      source.frameActivation = iterator->frameActivation;
      source.localDeclarationID = iterator->localDeclarationID;
      source.selectionRootType = iterator->useSelectionRootType;
      source.selectionAccessKind = iterator->useSelectionAccessKind;
      source.selectionBitOffset = iterator->useSelectionBitOffset;
      source.allocationScheme = iterator->useAllocationScheme;
      source.form = VPIObjectForm::Indexed;
      source.exactVpiType = iterator->useType;
      source.selectionSteps = iterator->useSelectionSteps;
      if (source.selectionAccessKind ==
          talos::reflection::VPIIndexedAccessKind::RelationElement)
        return makeIndexedPrefix(&source, source.selectionSteps.size());
      return makeIndexedHandle(&source, iterator->useSelectionRootType,
                               iterator->useSelectionAccessKind,
                               iterator->useSelectionSteps);
    }
    TALOS_RT_CATCH_ALL {
      setError(iterator->owner, "could not copy indexed iterator use",
               vpiSystem);
      return nullptr;
    }
  }
  vpiHandle result = makeSemanticObjectHandle(
      iterator->owner, iterator->useForm, iterator->useCursor,
      iterator->useSemanticCursor, iterator->useSemanticEdge, iterator->useType,
      iterator->useIntegralValue);
  if (result) {
    __vpiHandle *handle = findHandle(result);
    if (handle)
      handle->suppressSemanticAlias = iterator->useSuppressSemanticAlias;
    if (handle)
      handle->suppressSemanticDimension =
          iterator->useSuppressSemanticDimension;
    if (handle)
      handle->allocationScheme = iterator->useAllocationScheme;
  }
  return result;
}

} // namespace

bool vpi::interfaceArrayExtent(__vpiHandle *source,
                               const std::vector<VPISelectionStep> &steps,
                               talos_rt_design_cursor_v1 semantic,
                               int64_t &left, int64_t &right, uint64_t &count) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return false;
  if (info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    uint64_t ordinal = 0;
    left = info.range_left;
    right = info.range_right;
    return sourceIndexOrdinal(left, right, left, ordinal, count);
  }
  if (info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
      info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE)
    return false;
  ManagedExecutionScope managed(source->owner->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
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
  uint64_t word = 0;
  VPIContainerElementSnapshot metadata;
  if (!readManagedSelectionWord(source, steps, word) ||
      !sequentialContainerElement(source, semantic, word, std::nullopt,
                                  metadata))
    return false;
  if (metadata.size > INT64_MAX) {
    setError(source->owner, "virtual-interface array size exceeds VPI indices",
             vpiNotice);
    return false;
  }
  count = metadata.size;
  left = 0;
  right = count ? static_cast<int64_t>(count - 1) : -1;
  return true;
}

namespace {

// IEEE 1800-2023 37.22 detail 1: the range of a dynamic array or queue
// dimension is [0:n-1] for its current size n, and empty while it has no
// elements. An array of virtual interfaces counts its interface selections.
bool liveArrayExtent(__vpiHandle *array, talos_rt_design_cursor_v1 semantic,
                     int64_t &left, int64_t &right, uint64_t &count) {
  if (isVirtualInterfaceSequence(array, semantic))
    return interfaceArrayExtent(array, array->selectionSteps, semantic, left,
                                right, count);
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(array, semantic, info) ||
      (info.kind != TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY &&
       info.kind != TALOS_RT_DESIGN_SEMANTIC_QUEUE) ||
      !managedContainerLength(array, count))
    return false;
  if (count > INT64_MAX) {
    setError(array->owner, "array size exceeds VPI indices", vpiNotice);
    return false;
  }
  left = 0;
  right = count ? static_cast<int64_t>(count - 1) : -1;
  return true;
}

} // namespace

bool vpi::liveArrayRangeBounds(__vpiHandle *range, int64_t &left,
                               int64_t &right, uint64_t &count) {
  vpiHandle use = makeUseHandle(range);
  auto *source = findHandle(use);
  bool result = source && liveArrayExtent(source, range->semanticCursor, left,
                                          right, count);
  range->owner->handles.erase(reinterpret_cast<uintptr_t>(use));
  return result;
}

namespace {

// The leftmost range of a dynamic array or queue, whose bounds follow the
// array's current size each time they are queried.
vpiHandle makeLiveArrayRange(__vpiHandle *source,
                             talos_rt_design_cursor_v1 semantic) {
  TALOS_RT_TRY {
    auto range = std::make_unique<__vpiHandle>();
    range->owner = source->owner;
    range->kind = VPIHandleKind::Object;
    range->form = VPIObjectForm::Range;
    range->cursor = source->cursor;
    range->semanticCursor = semantic;
    range->exactVpiType = vpiRange;
    range->liveArrayRange = true;
    range->allocationScheme = source->allocationScheme;
    range->protectedObject = source->protectedObject;
    range->classDefinitionOrigin = source->classDefinitionOrigin;
    range->selectionSteps = source->selectionSteps;
    copyUseRecipe(*range, *source);
    return keepHandle(source->owner, std::move(range));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate a live array range", vpiSystem);
    return nullptr;
  }
}

} // namespace

bool vpi::fixedArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic))
    return false;
  TALOS_RT_TRY {
    for (;;) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(source, semantic, info))
        return false;
      if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
        shape.elementTypespec = semanticTypespecKind(source->owner, semantic);
        return shape.elementTypespec != 0;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(info.range_left, info.range_right,
                              info.range_left, ordinal, extent) ||
          shape.count > UINT64_MAX / extent)
        return false;
      shape.count *= extent;
      shape.dimensions.emplace_back(info.range_left, info.range_right);
      talos_rt_design_cursor_v1 element{};
      if (!semanticElement(source, semantic, element))
        return false;
      semantic = element;
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not inspect VPI array dimensions",
             vpiSystem);
    return false;
  }
}

bool vpi::netArrayShape(__vpiHandle *source, VPIFixedArrayShape &shape) {
  if (!fixedArrayShape(source, shape))
    return false;
  if (std::any_of(
          source->selectionSteps.begin(), source->selectionSteps.end(),
          [](const VPISelectionStep &step) { return step.memberSelection; }))
    return true;

  // IEEE 1800-2023 6.6.7. A user-defined nettype's array value is one net.
  // The declaration's dimensions precede the nettype's dimensions in the
  // semantic shape. Its existing vpiTypespec relation identifies the suffix.
  const auto *context = source->owner->context;
  VPIRelationRange range{};
  auto status = talos_rt_cached_vpi_relation_range(context, source->cursor,
                                                   vpiTypespec, false, &range);
  if (status == TALOS_RT_EOF)
    return true;
  talos_rt_design_cursor_v1 nettype{};
  uint32_t kind = 0;
  bool statement = false;
  if (status != TALOS_RT_OK ||
      talos_rt_cached_vpi_relation_target(context, range.first, &nettype, &kind,
                                          &statement) != TALOS_RT_OK)
    return false;
  if (kind != vpiNettypeDecl)
    return true;

  talos_rt_design_cursor_v1 semantic{};
  if (talos_rt_cached_design_semantic_root(context, nettype, &semantic) !=
      TALOS_RT_OK)
    return false;
  size_t dimensions = 0;
  for (;;) {
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(source, semantic, info))
      return false;
    if (info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY)
      break;
    if (++dimensions > shape.dimensions.size() ||
        !semanticElement(source, semantic, semantic))
      return false;
  }
  for (; dimensions != 0; --dimensions) {
    auto [left, right] = shape.dimensions.back();
    uint64_t ordinal = 0, extent = 0;
    if (!sourceIndexOrdinal(left, right, left, ordinal, extent))
      return false;
    shape.count /= extent;
    shape.dimensions.pop_back();
  }
  return true;
}

namespace {

bool flatIteratorShape(__vpiHandle *source, PLI_INT32 selector,
                       VPIFixedArrayShape &shape) {
  return selector == vpiNet ? netArrayShape(source, shape)
                            : fixedArrayShape(source, shape);
}

vpiHandle makeFlatArrayElement(__vpiHandle *source, uint64_t ordinal,
                               const VPIFixedArrayShape &shape) {
  if (shape.dimensions.empty() || ordinal >= shape.count ||
      shape.dimensions.size() > INT32_MAX)
    return nullptr;
  TALOS_RT_TRY {
    std::vector<PLI_INT32> indices;
    indices.reserve(shape.dimensions.size());
    uint64_t remaining = shape.count;
    for (auto [left, right] : shape.dimensions) {
      uint64_t unused = 0, extent = 0;
      if (!sourceIndexOrdinal(left, right, left, unused, extent))
        return nullptr;
      remaining /= extent;
      uint64_t offset = ordinal / remaining;
      ordinal %= remaining;
      __int128 index = left <= right ? static_cast<__int128>(left) + offset
                                     : static_cast<__int128>(left) - offset;
      if (index < INT32_MIN || index > INT32_MAX)
        return nullptr;
      indices.push_back(static_cast<PLI_INT32>(index));
    }
    return handleByIndices(reinterpret_cast<vpiHandle>(source->token),
                           static_cast<PLI_INT32>(indices.size()),
                           indices.data());
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not select flattened VPI array element",
             vpiSystem);
    return nullptr;
  }
}

vpiHandle makeSemanticIterator(__vpiHandle *source, PLI_INT32 selector) {
  talos_rt_design_cursor_v1 semantic{};
  if (!semanticCursorFor(source, semantic))
    return nullptr;
  talos_rt_design_semantic_type_info_v1 info{};
  if (!semanticTypeInfo(source, semantic, info))
    return nullptr;
  VPISemanticIteratorKind kind = VPISemanticIteratorKind::None;
  uint32_t sourceType = static_cast<uint32_t>(vpiTypeForHandle(source));
  if (!talos::reflection::findVPITraversal(
          sourceType, static_cast<uint32_t>(selector),
          talos::reflection::VPITraversalMode::Iterate))
    return nullptr;
  // 36.12.1 Table 36-10 details 2 and 6: vpiMemoryWord iterates an array's
  // elements exactly as vpiReg does.
  const bool variableElements = selector == vpiReg || selector == vpiMemoryWord;
  const bool netElements = sourceType == vpiNetArray && selector == vpiNet;
  if (variableElements && sourceType == vpiRegArray &&
      isVirtualInterfaceSequence(source, semantic)) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = source->owner;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = selector;
      iterator->semanticIterator =
          VPISemanticIteratorKind::LiveInterfaceElements;
      if (!collectInterfaceArraySelections(source,
                                           iterator->liveArraySelections) ||
          iterator->liveArraySelections.empty())
        return nullptr;
      copyUseRecipe(*iterator, *source);
      return keepHandle(source->owner, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(source->owner,
               "could not allocate virtual-interface array iterator",
               vpiSystem);
      return nullptr;
    }
  }
  if ((variableElements || selector == vpiVarSelect) &&
      isManagedArrayKind(info.kind)) {
    noticeManagedElementsUnavailable(source->owner);
    return nullptr;
  }
  // A var select (IEEE 1800-2023 37.17 detail 7, 37.19) is an element
  // selected by an expression. Talos does not create var select objects for
  // array elements yet; vpiReg iterates the elements themselves.
  if (selector == vpiVarSelect) {
    setError(source->owner,
             "var select objects of an array are not available through VPI",
             vpiNotice);
    return nullptr;
  }
  uint32_t relationSelector = 0;
  VPIFixedArrayShape shape;
  if (isStoredClassEventArray(source) &&
      relationElementSelectorForIteration(sourceType, selector,
                                          relationSelector) &&
      fixedArrayShape(source, shape) && !shape.dimensions.empty())
    kind = VPISemanticIteratorKind::FlatElements;
  else if ((variableElements || netElements) &&
           info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY) {
    // IEEE 1800-2023 37.16 detail 32 and 37.17 details 9 and 26. Walk
    // across all unpacked dimensions, keeping each packed leaf intact.
    if (variableElements && hasManagedArrayDimensionBelow(source, semantic)) {
      // The leaves of int fa[2][] are inside the dynamic arrays.
      noticeManagedElementsUnavailable(source->owner);
      return nullptr;
    }
    shape = {};
    if (!flatIteratorShape(source, selector, shape) || shape.dimensions.empty())
      return nullptr;
    // 38.23: an iteration with no objects is NULL, not an empty iterator, so
    // the first element must be selectable before the iterator exists.
    vpiHandle first = makeFlatArrayElement(source, 0, shape);
    if (!first)
      return nullptr;
    source->owner->handles.erase(reinterpret_cast<uintptr_t>(first));
    kind = VPISemanticIteratorKind::FlatElements;
  } else if (selector == vpiRange &&
             isDimensionForVPIObject(sourceType, info.kind, info.flags,
                                     source->suppressSemanticDimension))
    kind = VPISemanticIteratorKind::Ranges;
  else if (selector == vpiTypespecMember &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    kind = VPISemanticIteratorKind::TypespecMembers;
  else if ((selector == vpiElement || selector == vpiBit) &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY ||
            ((info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0)))
    kind = VPISemanticIteratorKind::Elements;
  else if (selector == vpiMember &&
           (info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_STRUCT ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_UNION ||
            info.kind == TALOS_RT_DESIGN_SEMANTIC_UNPACKED_UNION))
    kind = VPISemanticIteratorKind::ObjectMembers;
  if (kind == VPISemanticIteratorKind::None)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = source->owner;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = selector;
    iterator->semanticIterator = kind;
    iterator->cursor = source->cursor;
    iterator->semanticCursor = semantic;
    iterator->exactVpiType = sourceType;
    iterator->suppressSemanticDimension = source->suppressSemanticDimension;
    if (kind == VPISemanticIteratorKind::FlatElements)
      iterator->flatMemberCount = shape.count;
    copyUseRecipe(*iterator, *source);
    return keepHandle(source->owner, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(source->owner, "could not allocate semantic VPI iterator",
             vpiSystem);
    return nullptr;
  }
}

} // namespace

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_name(PLI_BYTE8 *name,
                                                         vpiHandle scope) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state || !name)
    return nullptr;
  __vpiHandle *base = nullptr;
  if (scope) {
    base = validate(scope);
    if (!base)
      return nullptr;
    if (!allowProtectedSource(base, "vpi_handle_by_name"))
      return nullptr;
  }
  std::string requested(name);
  if (requested == "$root" || requested == "\\$root ") {
    talos_rt_design_cursor_v1 root{};
    return talos_rt_cached_design_root(state->context, &root) == TALOS_RT_OK
               ? makeHandle(state, root)
               : nullptr;
  }
  bool absolute = requested.rfind("$root.", 0) == 0;
  if (absolute)
    requested.erase(0, 6);
  // IEEE 1800-2023 37.10 detail 6. A unit member's displayed full name
  // cannot be used for lookup, including relative lookup with a unit handle.
  if (talos::reflection::isVPICompilationUnitName(requested))
    return nullptr;
  uint32_t sourceType = 0;
  bool sourceClassDefinitionOrigin = false;
  std::string compatibilityName;
  if (scope && !absolute) {
    sourceType = static_cast<uint32_t>(vpiTypeForHandle(base));
    if (sourceType == vpiClassObj || sourceType == vpiClassVar ||
        sourceType == vpiFrame)
      return classPathByName(base, requested);
    sourceClassDefinitionOrigin = base->classDefinitionOrigin;
    std::string prefix;
    if (base->statement) {
      if (!statementScopeAllowsLookup(base))
        return nullptr;
      if (auto match =
              lookupStatementPath(state, base->cursor, true, requested)) {
        if (match->protectedParent) {
          setError(state, "hierarchical lookup crosses a protected VPI scope",
                   vpiError);
          return nullptr;
        }
        return makeRelatedHandle(base, match->cursor, match->type, true);
      }
      if (!fullNameForStatement(base, prefix))
        return nullptr;
    } else if (!nameFor(base, prefix)) {
      return nullptr;
    }
    if (talos::reflection::isVPICompilationUnitName(prefix))
      return nullptr;
    if (sourceType == vpiClassDefn || sourceType == vpiClassTypespec)
      return classPathByName(base, requested);
    if (prefix != "$root" && prefix != "\\$root ") {
      if (sourceType == vpiPackage) {
        if (prefix.size() < 2 ||
            prefix.compare(prefix.size() - 2, 2, "::") != 0)
          prefix.append("::");
        requested = prefix + requested;
      } else if (sourceType == vpiClassDefn) {
        compatibilityName = prefix + "." + requested;
        requested = prefix + "::" + requested;
      } else {
        requested = prefix + "." + requested;
      }
    }
  }
  talos_rt_design_cursor_v1 cursor{};
  std::string resolvedName = requested;
  size_t statementStart = std::string_view::npos;
  bool protectedParent = false;
  bool found =
      lookup(state, requested, cursor, &statementStart, &protectedParent);
  if (!found && !compatibilityName.empty()) {
    found = lookup(state, compatibilityName, cursor, &statementStart,
                   &protectedParent);
    if (found)
      resolvedName = compatibilityName;
  }
  if (!found && (!scope || absolute) &&
      (requested.size() < 2 ||
       requested.compare(requested.size() - 2, 2, "::") != 0)) {
    found = lookup(state, requested + "::", cursor, &statementStart,
                   &protectedParent);
    if (found)
      resolvedName = requested + "::";
  }
  if (!found) {
    if (protectedNameIntermediate(state, requested) ||
        (!compatibilityName.empty() &&
         protectedNameIntermediate(state, compatibilityName)))
      return nullptr;
    // A class variable's value supplies the receiver for the remainder of a
    // hierarchical name (37.33 detail 9). The prefix uses the ordinary index;
    // member ownership is resolved through the specialization's relations.
    for (size_t split = requested.rfind('.'); split != std::string::npos;
         split = split == 0 ? std::string::npos
                            : requested.rfind('.', split - 1)) {
      talos_rt_design_cursor_v1 prefix{};
      uint32_t prefixType = 0;
      std::string prefixName = requested.substr(0, split);
      vpiHandle prefixHandle = nullptr;
      if (designLookupByName(state, prefixName, prefix) &&
          talos_rt_cached_vpi_type(state->context, prefix, &prefixType) ==
              TALOS_RT_OK &&
          prefixType == vpiClassVar)
        prefixHandle = makeHandle(state, prefix, prefixType, false,
                                  sourceClassDefinitionOrigin);
      else if (!prefixName.empty() && prefixName.back() == ']')
        prefixHandle = handleSyntheticSelectionByName(
            state, prefixName, sourceClassDefinitionOrigin);
      if (!prefixHandle)
        continue;
      __vpiHandle *prefixObject =
          prefixHandle ? findHandle(prefixHandle) : nullptr;
      vpiHandle member =
          prefixObject && vpiTypeForHandle(prefixObject) == vpiClassVar &&
                  allowProtectedSource(prefixObject, "class lookup")
              ? classPathByName(prefixObject,
                                std::string_view(requested).substr(split + 1))
              : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(prefixHandle));
      if (member)
        return member;
    }
    // A selection that the named object refuses, such as an element of a
    // dynamic array, reports why; any other failure is a name not found.
    state->errorLevel = 0;
    if (vpiHandle indexed = handleSyntheticSelectionByName(
            state, requested, sourceClassDefinitionOrigin))
      return indexed;
    if (!compatibilityName.empty())
      if (vpiHandle indexed = handleSyntheticSelectionByName(
              state, compatibilityName, sourceClassDefinitionOrigin))
        return indexed;
    if (state->errorLevel == 0)
      setError(state, "hierarchical VPI name was not found", vpiNotice);
    return nullptr;
  }
  if (protectedParent) {
    setError(state, "hierarchical lookup crosses a protected VPI scope",
             vpiError);
    return nullptr;
  }
  // The statement walk already checked its own intermediate components.
  if (protectedNameIntermediate(state, resolvedName, statementStart))
    return nullptr;
  if (statementStart != std::string_view::npos) {
    uint32_t type = 0;
    if (talos_rt_cached_vpi_type(state->context, cursor, &type) != TALOS_RT_OK)
      return nullptr;
    return base && !absolute ? makeRelatedHandle(base, cursor, type, true)
                             : makeHandle(state, cursor, type, true);
  }
  talos_rt_design_info_v1 info{};
  uint32_t exactType = 0;
  if (talos_rt_cached_design_info(state->context, cursor, &info) !=
          TALOS_RT_OK ||
      talos_rt_cached_vpi_type(state->context, cursor, &exactType) !=
          TALOS_RT_OK ||
      exactType == 0 ||
      (info.capabilities & TALOS_RT_DESIGN_CAP_INTERNAL) != 0) {
    setError(state, "hierarchical name does not identify a VPI object",
             vpiNotice);
    return nullptr;
  }
  vpiHandle object =
      base && !absolute
          ? makeRelatedHandle(base, cursor, exactType)
          : makeHandle(state, cursor, exactType, false,
                       talos::runtime::hasClassDefinitionValueOrigin(
                           sourceType, sourceClassDefinitionOrigin, exactType));
  // A port has no full name; the name of a ref port is that of the ref obj that
  // the port declares (IEEE 1800-2023 37.14, 37.15).
  if (exactType == vpiPort && object)
    if (vpiHandle low = vpi_handle(vpiLowConn, object)) {
      // Both are in the scope of the port; only the last component can differ.
      std::string declared;
      if (vpiTypeForHandle(findHandle(low)) == vpiRefObj &&
          nameFor(findHandle(low), declared) &&
          declared.size() < resolvedName.size() &&
          resolvedName.compare(resolvedName.size() - declared.size() - 1,
                               std::string::npos, "." + declared) == 0) {
        vpi_release_handle(object);
        return low;
      }
      vpi_release_handle(low);
    }
  return object;
}

// IEEE 1800-2023 37.15 detail 3: the element or member that a ref port refers
// to. The design has a relation only to a whole object, so an element or a
// member is found from the high connection of the port, which can itself be a
// ref port.
static vpiHandle
refActualThroughPort(const talos::reflection::VPITraversalDescriptor *edge,
                     __vpiHandle *handle) {
  VPIRelationRange range{};
  talos_rt_design_cursor_v1 port{};
  uint32_t portType = 0;
  bool statement = false;
  if (!edge || handle->form != VPIObjectForm::Design ||
      talos_rt_cached_vpi_relation_range(handle->owner->context, handle->cursor,
                                         vpiPort, true,
                                         &range) != TALOS_RT_OK ||
      range.count != 1 ||
      talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                          &port, &portType,
                                          &statement) != TALOS_RT_OK ||
      statement)
    return nullptr;
  vpiHandle portHandle = makeHandle(handle->owner, port, portType);
  if (!portHandle)
    return nullptr;
  vpiHandle high = vpi_handle(vpiHighConn, portHandle);
  vpi_release_handle(portHandle);
  if (!high)
    return nullptr;
  uint32_t highType = static_cast<uint32_t>(vpi_get(vpiType, high));
  vpiHandle actual = nullptr;
  if (highType == vpiRefObj)
    actual = vpi_handle(vpiActual, high);
  else if (talos::reflection::vpiObjectSetContains(edge->targets, highType))
    return high;
  vpi_release_handle(high);
  return actual;
}

// IEEE 1800-2023 37.10 details 2 and 3: the innermost module, or instance, in
// which an object is. A declaration in a subroutine, block or interface has it
// from the scope that it belongs to.
static vpiHandle
enclosingInstanceHandle(const talos::reflection::VPITraversalDescriptor *edge,
                        PLI_INT32 type, uint32_t sourceType, vpiHandle object) {
  if (!edge || (type != vpiModule && type != vpiInstance) ||
      !talos::reflection::findVPITraversal(
          sourceType, vpiScope, talos::reflection::VPITraversalMode::Handle))
    return nullptr;
  vpiHandle scope = vpi_handle(vpiScope, object);
  if (!scope)
    return nullptr;
  uint32_t scopeType = static_cast<uint32_t>(vpi_get(vpiType, scope));
  if (talos::reflection::vpiObjectSetContains(edge->targets, scopeType))
    return scope;
  vpiHandle instance = nullptr;
  if (talos::reflection::findVPITraversal(
          scopeType, static_cast<uint32_t>(type),
          talos::reflection::VPITraversalMode::Handle))
    instance = vpi_handle(type, scope);
  else
    instance = enclosingInstanceHandle(edge, type, scopeType, scope);
  vpi_release_handle(scope);
  return instance;
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle(PLI_INT32 type,
                                                 vpiHandle reference) {
  VPICallScope vpiCallScope;
  // IEEE 1800-2023 37.42 detail 3: the call that invoked the application.
  if (!reference && type == vpiSysTfCall) {
    auto *state = requireState();
    if (!state || state->activeUserTask >= state->userTasks.size())
      return nullptr;
    const VPIUserTaskSite &site = state->userTasks[state->activeUserTask];
    vpiHandle result =
        makeHandle(state, site.cursor, vpiSysTaskCall, site.isStatement);
    if (auto *handle = findHandle(result)) {
      ContextMutexLock lock(state->context);
      handle->expressionFrameActivation =
          topFrame(state, state->context->activeLogicalProcessToken);
    }
    return result;
  }
  // IEEE 1800-2023 37.43 detail 4: the innermost executing activation.
  if (!reference && type == vpiFrame) {
    auto *state = requireState();
    if (!state)
      return nullptr;
    ContextMutexLock lock(state->context);
    return makeFrameHandle(
        state, topFrame(state, state->context->activeLogicalProcessToken));
  }
  __vpiHandle *handle = findHandle(reference);
  if (!handle)
    return nullptr;
  if (handle->kind == VPIHandleKind::Iterator) {
    if (type != vpiUse)
      return nullptr;
    return makeUseHandle(handle);
  }
  if (handle->kind == VPIHandleKind::TimeQueue)
    return nullptr;
  if (handle->kind == VPIHandleKind::InterModPath)
    return nullptr;
  if (handle->kind != VPIHandleKind::Object) {
    setError(handle->owner, "wrong-kind VPI handle");
    return nullptr;
  }
  if (!allowProtectedSource(handle, "vpi_handle"))
    return nullptr;
  uint32_t sourceType = handle->exactVpiType;
  if (sourceType == 0 &&
      talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                               &sourceType) != TALOS_RT_OK)
    return nullptr;
  // IEEE 1800-2023 37.42 detail 5: a user-defined call's registration.
  if (type == vpiUserSystf && sourceType == vpiSysTaskCall)
    if (const auto *site = userTaskForHandle(handle))
      return makeSystemTfHandle(handle->owner, site->registration->id);
  if (handle->form == VPIObjectForm::ContAssignBit) {
    if (type == vpiParent)
      return makeRelatedHandle(handle, handle->cursor, vpiContAssign, true);
    return nullptr;
  }
  if ((type == vpiLeftRange || type == vpiRightRange) &&
      (handle->liveArrayRange || ((handle->form == VPIObjectForm::Design ||
                                   handle->form == VPIObjectForm::Indexed) &&
                                  sourceType == vpiRegArray))) {
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    const bool typed = semanticCursorFor(handle, semantic) &&
                       semanticTypeInfo(handle, semantic, info);
    const bool interfaces =
        typed && isVirtualInterfaceSequence(handle, semantic);
    // IEEE 1800-2023 37.17 detail 6 and 37.22: the leftmost range of a
    // dynamic array or queue follows its current size, an associative array's
    // is always empty, and an empty range has no bounds. The storage of these
    // arrays holds a container reference whose packed range is not theirs.
    if (typed && info.kind == TALOS_RT_DESIGN_SEMANTIC_ASSOC_ARRAY)
      return nullptr;
    if (typed && (handle->liveArrayRange || interfaces ||
                  info.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
                  info.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)) {
      if (interfaces && !handle->liveArrayRange) {
        std::vector<std::vector<VPISelectionStep>> selections;
        if (!collectInterfaceArraySelections(handle, selections) ||
            selections.empty())
          return nullptr;
      }
      int64_t left = 0, right = 0;
      uint64_t count = 0;
      bool available =
          handle->liveArrayRange
              ? liveArrayRangeBounds(handle, left, right, count)
              : liveArrayExtent(handle, semantic, left, right, count);
      if (!available || !count)
        return nullptr;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
          type == vpiLeftRange ? left : right);
    }
  }
  if (handle->form == VPIObjectForm::Design && sourceType == vpiFunction &&
      (type == vpiLeftRange || type == vpiRightRange)) {
    __vpiHandle variable;
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    if (!functionReturnVariable(handle, variable) ||
        !semanticCursorFor(&variable, semantic) ||
        !semanticTypeInfo(&variable, semantic, info) ||
        !isDimensionForVPIObject(variable.exactVpiType, info.kind,
                                 info.flags) ||
        (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0 ||
        isEmptyDimension(info.kind))
      return nullptr;
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, variable.cursor,
        semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
        type == vpiLeftRange ? info.range_left : info.range_right);
  }
  if (rejectUnavailableInheritanceRelation(handle, type, false))
    return nullptr;
  if ((type == vpiTypespec || type == vpiExpr) &&
      isUnresolvedTypeAlias(handle)) {
    setError(handle->owner,
             "unresolved typedef has no effective type or parameter default",
             vpiNotice);
    return nullptr;
  }
  if (type == vpiTypespec && rejectUnresolvedParameterQuery(handle))
    return nullptr;
  if (type == vpiTypespec && handle->form == VPIObjectForm::Design) {
    VPIExpressionInfo expression{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK &&
        expression.sourceOnly) {
      setError(handle->owner, "source expression has no elaborated result type",
               vpiNotice);
      return nullptr;
    }
  }
  if (type == vpiExpr && handle->form == VPIObjectForm::Design &&
      (sourceType == vpiParameter || sourceType == vpiTypeParameter)) {
    talos_rt_design_info_v1 info{};
    if (!infoFor(handle, info))
      return nullptr;
    if ((info.capabilities &
         TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT) != 0) {
      setError(handle->owner, "original parameter default form is unavailable",
               vpiNotice);
      return nullptr;
    }
  }
  if (((type == vpiExpr && sourceType == vpiTypeParameter) ||
       (type == vpiRhs && sourceType == vpiParamAssign)) &&
      handle->form == VPIObjectForm::Design) {
    VPITypeDefaultInfo original{};
    auto status = talos_rt_cached_vpi_type_default(handle->owner->context,
                                                   handle->cursor, &original);
    if (status == TALOS_RT_OK)
      return makeTypespecHandle(handle->owner, handle->cursor,
                                original.semantic, true, false, true);
    if (status != TALOS_RT_EOF)
      return nullptr;
  }
  if (handle->form == VPIObjectForm::Frame) {
    ContextMutexLock lock(handle->owner->context);
    const auto found = handle->owner->frames.find(handle->frameActivation);
    if (found == handle->owner->frames.end())
      return nullptr;
    const auto &frame = found->second;
    if (type == vpiParent)
      return makeFrameHandle(handle->owner, frame.parent);
    if (type == vpiThread)
      return frame.logicalProcess
                 ? makeThreadHandle(handle->owner, frame.logicalProcess)
                 : nullptr;
    if (type == vpiOrigin || type == vpiStmt) {
      if (type == vpiStmt && frame.statementUnavailable) {
        setError(handle->owner, "current source statement is unavailable",
                 vpiNotice);
        return nullptr;
      }
      const auto cursor = type == vpiOrigin ? frame.origin : frame.statement;
      if (!cursor.offset)
        return nullptr;
      uint32_t exact = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, cursor, &exact) !=
          TALOS_RT_OK) {
        setError(handle->owner, "invalid VPI frame source metadata",
                 vpiInternal);
        return nullptr;
      }
      auto result = makeHandle(handle->owner, cursor, exact,
                               type == vpiStmt || frame.originIsStatement);
      if (type == vpiStmt)
        if (auto *statement = findHandle(result))
          statement->expressionFrameActivation = frame.id;
      return result;
    }
    return nullptr;
  }
  if (handle->form == VPIObjectForm::Thread) {
    if (type == vpiParent)
      return threadParent(handle);
    if (type == vpiOrigin) {
      uint64_t codeUnit = UINT64_MAX;
      auto status = talos_rt_logical_process_origin(
          handle->owner->context, handle->logicalProcess, &codeUnit);
      if (status != TALOS_RT_OK) {
        setError(handle->owner, "VPI thread activation lookup failed",
                 status == TALOS_RT_OUT_OF_RESOURCES ? vpiSystem : vpiInternal);
        return nullptr;
      }
      talos_rt_design_cursor_v1 statement{};
      status = talos_rt_cached_vpi_thread_origin(handle->owner->context,
                                                 codeUnit, &statement);
      if (status == TALOS_RT_EOF) {
        setError(handle->owner, "VPI thread source statement is unavailable",
                 vpiNotice);
        return nullptr;
      }
      uint32_t statementType = 0;
      if (status != TALOS_RT_OK ||
          talos_rt_cached_vpi_type(handle->owner->context, statement,
                                   &statementType) != TALOS_RT_OK) {
        setError(handle->owner, "VPI thread source statement lookup failed",
                 vpiInternal);
        return nullptr;
      }
      // The source statement is immutable elaboration inventory. Its lexical
      // owner and lifetime are independent of this dynamic thread activation.
      return makeHandle(handle->owner, statement, statementType, true);
    }
    if (type == vpiFrame) {
      ContextMutexLock lock(handle->owner->context);
      return makeFrameHandle(handle->owner,
                             topFrame(handle->owner, handle->logicalProcess));
    }
    return nullptr;
  }
  if (sourceType == vpiClassVar && type == vpiClassObj)
    return makeClassObjectHandle(handle);
  if (handle->form == VPIObjectForm::SnapshotValue) {
    const auto *relation = talos::reflection::findVPITraversal(
        sourceType, type, talos::reflection::VPITraversalMode::Handle);
    if (relation && (type == vpiLeftRange || type == vpiRightRange)) {
      int64_t bound = 0;
      if (handle->snapshot->array) {
        if (handle->snapshot->associative || handle->snapshot->children.empty())
          return nullptr;
        bound = type == vpiLeftRange ? handle->snapshot->arrayLeft
                                     : handle->snapshot->arrayRight;
      } else {
        talos_rt_design_semantic_type_info_v1 info{};
        if (!semanticTypeInfo(handle, handle->snapshot->semantic, info) ||
            !(info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE))
          return nullptr;
        bound = type == vpiLeftRange ? info.range_left : info.range_right;
      }
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->snapshot->semantic, type == vpiLeftRange ? 0 : 1, vpiConstant,
          bound);
    }
    if (relation && type == vpiIndex && handle->snapshot->bitSelection)
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->snapshot->semantic, handle->snapshot->parentOrdinal,
          vpiConstant, handle->snapshot->bitIndex);
    if (relation && type == vpiIndex && handle->snapshot->parent &&
        handle->snapshot->parent->array) {
      const auto *parent = handle->snapshot->parent;
      if (handle->snapshot->indexExpression)
        return nullptr;
      if (parent->associative)
        return makeSnapshotHandle(
            handle->owner, handle->cursor,
            std::shared_ptr<const VPISnapshotValue>(
                handle->snapshot,
                parent->indices[handle->snapshot->parentOrdinal]));
      const int64_t index =
          parent->arrayLeft >= parent->arrayRight
              ? parent->arrayLeft -
                    static_cast<int64_t>(handle->snapshot->parentOrdinal)
              : parent->arrayLeft +
                    static_cast<int64_t>(handle->snapshot->parentOrdinal);
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          parent->semantic, handle->snapshot->parentOrdinal, vpiConstant,
          index);
    }
    if (type == vpiParent) {
      const auto *parent = snapshotParentValue(handle, *handle->snapshot);
      if (parent && relation &&
          talos::reflection::vpiObjectSetContains(relation->targets,
                                                  parent->exactType))
        return makeSnapshotHandle(
            handle->owner, handle->cursor,
            std::shared_ptr<const VPISnapshotValue>(handle->snapshot, parent));
    }
    return type == vpiTypespec || type == vpiClassTypespec
               ? makeSemanticRelation(handle, type)
               : nullptr;
  }
  if (sourceType == vpiVirtualInterfaceVar && type == vpiActual)
    return virtualInterfaceActual(handle);
  if (sourceType == vpiClockingBlock && type == vpiActual &&
      handle->form == VPIObjectForm::Design) {
    VPIExpressionInfo reference{};
    if (talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &reference) == TALOS_RT_OK &&
        reference.sourceOnly) {
      talos_rt_design_cursor_v1 actual{};
      return readVirtualClockingActual(handle, actual)
                 ? makeHandle(handle->owner, actual, vpiClockingBlock)
                 : nullptr;
    }
  }
  if (handle->form == VPIObjectForm::ClassObject)
    return type == vpiClassTypespec ? classObjectTypespec(handle) : nullptr;
  if (handle->dynamicObject && type == vpiParent && sourceType == vpiConstraint)
    return makeReceiverHandle(handle);
  if (handle->form == VPIObjectForm::Indexed && type == vpiScope &&
      talos::reflection::findVPITraversal(
          sourceType, vpiScope, talos::reflection::VPITraversalMode::Handle)) {
    VPIClassMemberBinding member{};
    if (talos_rt_cached_vpi_class_member(handle->owner->context, handle->cursor,
                                         &member) == TALOS_RT_OK) {
      if (handle->dynamicObject)
        return makeReceiverHandle(handle);
      uint32_t ownerType = 0;
      if (talos_rt_cached_vpi_type(handle->owner->context, member.ownerScope,
                                   &ownerType) != TALOS_RT_OK)
        return nullptr;
      return makeRelatedHandle(handle, member.ownerScope, ownerType, false);
    }
  }
  // Class-variable type queries denote the declared specialization even
  // when the image also records a lexical typedef-use relation (37.32/37.33).
  // The semantic path retains the lexical exception for class definitions.
  if (sourceType == vpiClassVar &&
      (type == vpiTypespec || type == vpiClassTypespec))
    return makeSemanticRelation(handle, type);
  if (handle->form == VPIObjectForm::Indexed && type == vpiIndex) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiIndex, talos::reflection::VPITraversalMode::Handle);
    if (!edge || !supportsIndexQuery(handle, sourceType))
      return nullptr;
    const VPISelectionStep &step = handle->selectionSteps.back();
    if (step.associativeKey)
      return makeSnapshotHandle(handle->owner, handle->cursor,
                                step.associativeKey->expression);
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
        step.semanticType, step.selectionOrdinal, vpiConstant, step.index);
  }
  if (handle->form == VPIObjectForm::Design && type == vpiIndex &&
      sourceType != vpiVarSelect && !isSourceSelection(handle)) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiIndex, talos::reflection::VPITraversalMode::Handle);
    std::vector<VPISelectionStep> indices;
    if (!edge || !staticArrayMemberIndexSteps(handle, indices) ||
        indices.empty())
      return nullptr;
    const VPISelectionStep &step = indices.back();
    return makeSemanticObjectHandle(
        handle->owner, VPIObjectForm::IntegralConstant, handle->cursor, {},
        step.selectionOrdinal, vpiConstant, step.index);
  }
  if (handle->form == VPIObjectForm::Indexed && type == vpiParent) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiParent, talos::reflection::VPITraversalMode::Handle);
    if (!edge || handle->selectionSteps.empty())
      return nullptr;
    if (handle->exactVpiType == vpiPortBit)
      return makeIndexedPrefix(handle, 0);
    return makeIndexedPrefix(handle, indexedParentPrefixCount(handle));
  }
  if (handle->form == VPIObjectForm::Design &&
      sourceType == vpiInterconnectNet && type == vpiParent) {
    VPIArrayMemberInfo member{};
    std::vector<VPISelectionStep> indices;
    if (talos_rt_cached_vpi_array_member(handle->owner->context, handle->cursor,
                                         &member) != TALOS_RT_OK ||
        !staticArrayMemberIndexSteps(handle, indices) || indices.empty())
      return nullptr;
    uint32_t rootType = 0;
    if (talos_rt_cached_vpi_type(handle->owner->context, member.array,
                                 &rootType) != TALOS_RT_OK)
      return nullptr;
    if (indices.size() == 1)
      return makeHandle(handle->owner, member.array, rootType);
    const auto *access = talos::reflection::findVPIIndexedAccess(rootType);
    if (!access || access->accessKind !=
                       talos::reflection::VPIIndexedAccessKind::RelationElement)
      return nullptr;
    TALOS_RT_TRY {
      std::vector<PLI_INT32> prefix;
      prefix.reserve(indices.size() - 1);
      for (size_t ordinal = 0; ordinal + 1 != indices.size(); ++ordinal) {
        const VPISelectionStep &step = indices[ordinal];
        if (step.index < INT32_MIN || step.index > INT32_MAX)
          return nullptr;
        prefix.push_back(static_cast<PLI_INT32>(step.index));
      }
      __vpiHandle root;
      root.owner = handle->owner;
      root.cursor = member.array;
      root.exactVpiType = rootType;
      root.selectionAccessKind = access->accessKind;
      root.protectedObject = handle->protectedObject;
      return handleRelationByIndices(
          &root, *access, static_cast<PLI_INT32>(prefix.size()), prefix.data());
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner,
               "could not allocate interconnect parent selection", vpiSystem);
      return nullptr;
    }
  }
  auto makeSimulatedNetHandle = [&](talos_rt_design_cursor_v1 target,
                                    uint32_t targetType) -> vpiHandle {
    if (handle->form == VPIObjectForm::Design)
      return makeHandle(
          handle->owner, target, targetType, false,
          talos::runtime::hasClassDefinitionValueOrigin(
              sourceType, handle->classDefinitionOrigin, targetType));
    if (handle->form != VPIObjectForm::Indexed ||
        handle->selectionSteps.empty())
      return nullptr;
    if (target.offset == handle->cursor.offset)
      return makeIndexedPrefix(handle, handle->selectionSteps.size());
    TALOS_RT_TRY {
      __vpiHandle source;
      source.owner = handle->owner;
      source.form = VPIObjectForm::Indexed;
      source.cursor = target;
      source.exactVpiType = targetType;
      source.protectedObject = handle->protectedObject;
      source.allocationScheme = handle->allocationScheme;
      source.classDefinitionOrigin = handle->classDefinitionOrigin;
      source.selectionRootType = targetType;
      const auto *access = talos::reflection::findVPIIndexedAccess(targetType);
      if (!access)
        return nullptr;
      source.selectionAccessKind = access->accessKind;
      if (!fixedProtectionFor(handle->owner, target, source.protectedObject))
        return nullptr;

      talos_rt_design_info_v1 selectedInfo{};
      if (!infoFor(handle, selectedInfo) || selectedInfo.bit_width == 0)
        return nullptr;
      const uint64_t desiredOffset = handle->selectionBitOffset;
      const uint64_t desiredWidth = selectedInfo.bit_width;
      std::vector<VPISelectionStep> steps;
      steps.reserve(handle->selectionSteps.size());
      uint64_t containingOffset = 0;
      while (true) {
        talos_rt_design_info_v1 rootInfo{};
        if (talos_rt_cached_design_info(handle->owner->context, target,
                                        &rootInfo) != TALOS_RT_OK ||
            rootInfo.type_offset == 0)
          return nullptr;
        talos_rt_design_cursor_v1 physical{
            steps.empty() ? rootInfo.type_offset
                          : steps.back().physicalType.offset};
        talos_rt_design_type_info_v1 typeInfo{};
        if (talos_rt_cached_design_type_info(handle->owner->context, physical,
                                             &typeInfo) != TALOS_RT_OK)
          return nullptr;
        bool isArray = typeInfo.kind == TALOS_RT_DESIGN_TYPE_ARRAY;
        bool packed = (typeInfo.flags & TALOS_RT_DESIGN_TYPE_PACKED) != 0;
        uint64_t childWidth = 1;
        if (isArray) {
          talos_rt_design_type_info_v1 element{};
          if (typeInfo.element_type.offset == 0 ||
              talos_rt_cached_design_type_info(handle->owner->context,
                                               typeInfo.element_type,
                                               &element) != TALOS_RT_OK ||
              element.bit_width == 0)
            return nullptr;
          childWidth = element.bit_width;
        } else if (!packed || typeInfo.bit_width <= 1) {
          return nullptr;
        }
        uint64_t distance =
            typeInfo.range_left >= typeInfo.range_right
                ? static_cast<uint64_t>(typeInfo.range_left) -
                      static_cast<uint64_t>(typeInfo.range_right)
                : static_cast<uint64_t>(typeInfo.range_right) -
                      static_cast<uint64_t>(typeInfo.range_left);
        if (distance == UINT64_MAX)
          return nullptr;
        uint64_t extent = distance + 1;
        if (desiredOffset < containingOffset ||
            desiredWidth > typeInfo.bit_width ||
            desiredOffset - containingOffset >
                typeInfo.bit_width - desiredWidth)
          return nullptr;
        uint64_t localOffset = desiredOffset - containingOffset;
        uint64_t storageOrdinal = localOffset / childWidth;
        if (storageOrdinal >= extent)
          return nullptr;
        uint64_t ordinal =
            packed ? extent - 1 - storageOrdinal : storageOrdinal;
        __int128 index =
            typeInfo.range_left <= typeInfo.range_right
                ? static_cast<__int128>(typeInfo.range_left) + ordinal
                : static_cast<__int128>(typeInfo.range_left) - ordinal;
        if (index < std::numeric_limits<int64_t>::min() ||
            index > std::numeric_limits<int64_t>::max() ||
            !appendIndexedSelection(&source, access->accessKind,
                                    static_cast<int64_t>(index), steps))
          return nullptr;
        containingOffset = steps.back().bitOffset;
        if (containingOffset == desiredOffset &&
            steps.back().bitWidth == desiredWidth)
          break;
        if (steps.back().bitWidth < desiredWidth ||
            desiredOffset < containingOffset ||
            desiredOffset - containingOffset >
                steps.back().bitWidth - desiredWidth)
          return nullptr;
      }
      source.selectionBitOffset = desiredOffset;
      return makeIndexedHandle(&source, targetType, access->accessKind,
                               std::move(steps));
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not copy simulated-net selection",
               vpiSystem);
      return nullptr;
    }
  };
  const auto *edge = talos::reflection::findVPITraversal(
      sourceType, static_cast<uint32_t>(type),
      talos::reflection::VPITraversalMode::Handle);
  if (edge && edge->automaticRelation ==
                  talos::reflection::VPIAutomaticRelation::EnclosingInstance) {
    // IEEE 1800-2023 37.10 details 2 and 3. Indexed handles start at
    // their declaration. Source selects reach it through their operands,
    // even when they are written in a different instance.
    const auto *context = handle->owner->context;
    talos_rt_design_cursor_v1 owner = handle->cursor;
    if (handle->form == VPIObjectForm::Design) {
      VPIExpressionInfo expression{};
      while (talos_rt_cached_vpi_expression(context, owner, &expression) ==
             TALOS_RT_OK) {
        uint32_t operandType = 0;
        if (talos_rt_cached_vpi_expression_operand(context, owner, 0, &owner,
                                                   &operandType) != TALOS_RT_OK)
          return nullptr;
      }
    }
    talos_rt_design_cursor_v1 declaration = owner;
    while (talos_rt_cached_design_parent(context, owner, &owner) ==
           TALOS_RT_OK) {
      uint32_t ownerType = 0;
      if (talos_rt_cached_vpi_type(context, owner, &ownerType) != TALOS_RT_OK)
        return nullptr;
      if (talos::reflection::vpiObjectSetContains(edge->targets, ownerType))
        return makeHandle(handle->owner, owner, ownerType);
    }
    if (type == vpiInstance) {
      // Package declarations have no physical instance ancestor. The
      // declaration records its lexical instance, including for selections.
      VPIRelationRange range{};
      uint32_t ownerType = 0;
      bool ownerIsStatement = false;
      if (sourceType == vpiInterconnectNet ||
          sourceType == vpiInterconnectArray) {
        VPIArrayMemberInfo member{};
        // Array projections reuse the outer declaration's instance relation.
        // Detect a cycle if a hand-authored image has recursive parents.
        uint64_t checkpoint = declaration.offset, distance = 1, traversed = 0;
        while (talos_rt_cached_vpi_array_member(context, declaration,
                                                &member) == TALOS_RT_OK) {
          declaration = member.array;
          if (declaration.offset == checkpoint)
            return nullptr;
          if (++traversed == distance) {
            checkpoint = declaration.offset;
            distance *= 2;
            traversed = 0;
          }
        }
      }
      if (talos_rt_cached_vpi_relation_range(context, declaration, vpiInstance,
                                             false, &range) == TALOS_RT_OK &&
          talos_rt_cached_vpi_relation_target(context, range.first, &owner,
                                              &ownerType,
                                              &ownerIsStatement) == TALOS_RT_OK)
        return makeRelatedHandle(handle, owner, ownerType, ownerIsStatement);
    }
    return nullptr;
  }
  if (edge &&
      edge->automaticRelation ==
          talos::reflection::VPIAutomaticRelation::IndexedContainerLookup) {
    // IEEE 1800-2023 37.85. Only generated scopes that are indexed array
    // members have a containing array.
    VPIArrayMemberInfo member{};
    const auto *context = handle->owner->context;
    if (handle->form != VPIObjectForm::Design ||
        talos_rt_cached_vpi_array_member(context, handle->cursor, &member) !=
            TALOS_RT_OK ||
        !talos::reflection::vpiObjectSetContains(edge->targets,
                                                member.arrayType))
      return nullptr;
    return makeRelatedHandle(handle, member.array, member.arrayType, false);
  }
  if (type == vpiInstance && edge && handle->form == VPIObjectForm::Design &&
      talos::reflection::vpiObjectSetContains(
          talos::reflection::VPIObjectSetID::AssertionTargetObjects,
          sourceType)) {
    // IEEE 1800-2023 37.49. Reuse the directive's physical instance without
    // looking up a relation row. Root-owned directives can have an explicit
    // lexical package relation, which is resolved below.
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceKind = 0;
    if (talos_rt_cached_vpi_physical_assertion_instance(
            handle->owner->context, handle->cursor, sourceType, instance,
            instanceKind))
      return makeRelatedHandle(handle, instance, instanceKind);
  }
  VPIRelationRange range{};
  bool indexedSimNet =
      handle->form == VPIObjectForm::Indexed && type == vpiSimNet;
  // An indexed part of a variable shares its declaration's lexical owners.
  const bool indexedScope =
      handle->form == VPIObjectForm::Indexed && edge &&
      edge->automaticRelation ==
          talos::reflection::VPIAutomaticRelation::ParentScope;
  const bool subroutineInstance =
      type == vpiInstance && edge &&
      (sourceType == vpiTask || sourceType == vpiFunction);
  talos_rt_status relationStatus =
      !subroutineInstance && (handle->form == VPIObjectForm::Design ||
                              indexedSimNet || indexedScope)
          ? talos_rt_cached_vpi_relation_range(
                handle->owner->context, handle->cursor,
                static_cast<uint32_t>(type), false, &range)
          : TALOS_RT_EOF;
  if (relationStatus == TALOS_RT_OK) {
    talos_rt_design_cursor_v1 target{};
    uint32_t targetType = 0;
    bool targetIsStatement = false;
    if (talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                            &target, &targetType,
                                            &targetIsStatement) != TALOS_RT_OK)
      return nullptr;
    if (indexedSimNet) {
      if (targetIsStatement)
        return nullptr;
      return makeSimulatedNetHandle(target, targetType);
    }
    if (indexedScope &&
        !talos::reflection::vpiObjectSetContains(edge->targets, targetType))
      return nullptr;
    if (handle->dynamicObject && type == vpiScope &&
        targetType == vpiClassTypespec)
      return makeReceiverHandle(handle);
    return makeRelatedHandle(handle, target, targetType, targetIsStatement);
  }
  if (relationStatus != TALOS_RT_EOF)
    return nullptr;
  if (type == vpiInstance && edge && handle->form == VPIObjectForm::Design &&
      (sourceType == vpiClassDefn || sourceType == vpiTypeParameter ||
       subroutineInstance)) {
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceType = 0;
    auto status = talos_rt_cached_vpi_lexical_instance(
        handle->owner->context, handle->cursor, instance, instanceType);
    if (status == TALOS_RT_OK)
      return makeHandle(handle->owner, instance, instanceType);
    // Definition-member type parameters can use their physical instance.
    if (status != TALOS_RT_EOF || sourceType != vpiTypeParameter)
      return nullptr;
  }
  if (type == vpiSimNet &&
      (handle->form == VPIObjectForm::Design || indexedSimNet)) {
    uint32_t rootType = 0;
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, vpiSimNet, talos::reflection::VPITraversalMode::Handle);
    if (edge &&
        talos_rt_cached_vpi_type(handle->owner->context, handle->cursor,
                                 &rootType) == TALOS_RT_OK &&
        talos::reflection::vpiObjectSetContains(edge->targets, rootType))
      return makeSimulatedNetHandle(handle->cursor, rootType);
  }
  if ((type == vpiLeftRange || type == vpiRightRange) &&
      !isTypespecVPIKind(sourceType) &&
      (handle->form == VPIObjectForm::Design ||
       handle->form == VPIObjectForm::Indexed)) {
    const auto *edge = talos::reflection::findVPITraversal(
        sourceType, static_cast<uint32_t>(type),
        talos::reflection::VPITraversalMode::Handle);
    talos_rt_design_info_v1 info{};
    if (edge && infoFor(handle, info)) {
      if (sourceType == vpiParameter) {
        if ((info.capabilities &
             TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE) == 0)
          return nullptr;
        talos_rt_design_cursor_v1 semanticCursor{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(handle, semanticCursor) ||
            !semanticTypeInfo(handle, semanticCursor, semanticInfo) ||
            semanticInfo.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY ||
            (semanticInfo.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) == 0)
          return nullptr;
        int64_t value = type == vpiLeftRange ? semanticInfo.range_left
                                             : semanticInfo.range_right;
        return makeSemanticObjectHandle(
            handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
            semanticCursor, type == vpiLeftRange ? 0 : 1, vpiConstant, value);
      }
      if (handle->form == VPIObjectForm::Design && sourceType == vpiIODecl) {
        talos_rt_design_cursor_v1 semanticCursor{};
        talos_rt_design_semantic_type_info_v1 semanticInfo{};
        if (!semanticCursorFor(handle, semanticCursor) ||
            !semanticTypeInfo(handle, semanticCursor, semanticInfo) ||
            !isDimensionForVPIObject(sourceType, semanticInfo.kind,
                                     semanticInfo.flags,
                                     handle->suppressSemanticDimension) ||
            isEmptyDimension(semanticInfo.kind))
          return nullptr;
      }
      int64_t value = type == vpiLeftRange ? info.range_left : info.range_right;
      return makeSemanticObjectHandle(
          handle->owner, VPIObjectForm::IntegralConstant, handle->cursor,
          handle->semanticCursor, type == vpiLeftRange ? 0 : 1, vpiConstant,
          value);
    }
  }
  if (vpiHandle semantic = makeSemanticRelation(handle, type))
    return semantic;
  if (edge && edge->automaticRelation ==
                  talos::reflection::VPIAutomaticRelation::ParentScope) {
    // Static declarations and anchored code units carry lexical ownership in
    // relation records. Their physical owner only makes the image reachable.
    if (!handle->statement) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info) ||
          info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
          (info.capabilities & TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR) != 0)
        return enclosingInstanceHandle(edge, type, sourceType, reference);
    }
    talos_rt_design_cursor_v1 parent{};
    uint32_t parentType = 0;
    bool parentIsStatement = false;
    talos_rt_status parentStatus =
        handle->statement
            ? talos_rt_cached_vpi_statement_enclosing_scope(
                  handle->owner->context, handle->cursor, &parent,
                  &parentIsStatement)
            : talos_rt_cached_design_parent(handle->owner->context,
                                            handle->cursor, &parent);
    if (parentStatus != TALOS_RT_OK ||
        talos_rt_cached_vpi_type(handle->owner->context, parent, &parentType) !=
            TALOS_RT_OK ||
        !talos::reflection::vpiObjectSetContains(edge->targets, parentType))
      return enclosingInstanceHandle(edge, type, sourceType, reference);
    return makeHandle(
        handle->owner, parent, parentType, parentIsStatement,
        talos::runtime::hasClassDefinitionValueOrigin(
            sourceType, handle->classDefinitionOrigin, parentType));
  }
  // A hierarchical spelling does not establish a VPI relation. Queries
  // without a generated edge or an explicit/semantic target return NULL.
  if (sourceType == vpiRefObj && type == vpiActual)
    return refActualThroughPort(edge, handle);
  return enclosingInstanceHandle(edge, type, sourceType, reference);
}

static vpiHandle iterateTimingCheckArguments(__vpiHandle *check) {
  VPIState *state = check->owner;
  const auto *context = state->context;
  using namespace talos::reflection;
  auto flags = talos_rt_cached_vpi_timing_check_flags(context, check->cursor);
  if (!flags || (*flags & timingCheckArgumentsUnavailable))
    return nullptr;
  const auto &layout = *vpiTimingCheckLayout(*flags & timingCheckTypeMask);
  std::array<VPIRelationRange, 4> ranges{};
  size_t count = 0;
  auto append = [&](uint32_t selector, bool iterate) {
    VPIRelationRange range{};
    if (talos_rt_cached_vpi_relation_range(context, check->cursor, selector,
                                           iterate, &range) == TALOS_RT_OK)
      ranges[count++] = range;
  };
  // The setup prototype writes the data event first. The terminal handles
  // and limit expression are shared with their individually named relations.
  if (layout.data == 0)
    append(vpiTchkDataTerm, false);
  append(vpiTchkRefTerm, false);
  if (layout.data == 1)
    append(vpiTchkDataTerm, false);
  VPIRelationRange delay{};
  if (talos_rt_cached_vpi_relation_range(context, check->cursor, vpiDelay,
                                         false, &delay) == TALOS_RT_OK) {
    talos_rt_design_cursor_v1 target{};
    uint32_t kind = 0;
    bool statement = false;
    if (talos_rt_cached_vpi_relation_target(context, delay.first, &target,
                                            &kind, &statement) != TALOS_RT_OK)
      return nullptr;
    VPIExpressionInfo expression{};
    if (kind == vpiOperation &&
        talos_rt_cached_vpi_expression(context, target, &expression) ==
            TALOS_RT_OK &&
        expression.code == talos::reflection::vpiPathDelayListOperation) {
      if (talos_rt_cached_vpi_relation_range(context, target, vpiOperand, true,
                                             &delay) != TALOS_RT_OK)
        return nullptr;
    }
    ranges[count++] = delay;
  }
  append(vpiExpr, true);
  if (count == 0)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = state;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = vpiExpr;
    iterator->relationIterator = true;
    iterator->relationRange = ranges.front();
    iterator->relationRanges.assign(ranges.begin(), ranges.begin() + count);
    copyUseRecipe(*iterator, *check);
    return keepHandle(state, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI timing-check argument iterator",
             vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_iterate(PLI_INT32 type,
                                                  vpiHandle reference) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  if (reference) {
    __vpiHandle *path = findHandle(reference);
    if (!path)
      return nullptr;
    if (path->kind == VPIHandleKind::InterModPath) {
      if (type != vpiPorts)
        return nullptr;
      TALOS_RT_TRY {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->interModPathEndpoints = path->interModPathEndpoints;
        iterator->interModPathIterator = true;
        return keepHandle(state, std::move(iterator));
      }
      TALOS_RT_CATCH_ALL {
        setError(state, "could not allocate VPI intermodule-path iterator",
                 vpiSystem);
        return nullptr;
      }
    }
  }
  if (type == vpiCallback && !reference) {
    std::vector<talos_rt_design_cursor_v1> callbacks;
    TALOS_RT_TRY {
      callbacks.reserve(state->callbacks.size());
      for (uint64_t id : state->callbackOrder)
        if (state->callbacks.find(id) != state->callbacks.end())
          callbacks.push_back({id});
      std::vector<uint64_t> valueChanges;
      state->valueChanges.appendIDs(valueChanges);
      const size_t ordinaryCount = callbacks.size();
      for (uint64_t id : valueChanges)
        callbacks.push_back({id});
      if (callbacks.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->items = std::move(callbacks);
      // The iterator's otherwise unused scalar splits its cold snapshot into
      // ordinary and pooled registrations, without expanding every item.
      iterator->integralValue = static_cast<int64_t>(ordinaryCount);
      iterator->callbackIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI callback iterator", vpiSystem);
      return nullptr;
    }
  }
  if (type == vpiUserSystf && !reference) {
    std::vector<talos_rt_design_cursor_v1> systemTfs;
    TALOS_RT_TRY {
      systemTfs.reserve(state->systemTfs.size());
      for (uint64_t id : state->systemTfOrder)
        if (state->systemTfs.find(id) != state->systemTfs.end())
          systemTfs.push_back({id});
      if (systemTfs.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->items = std::move(systemTfs);
      iterator->systemTfIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI system task/function iterator",
               vpiSystem);
      return nullptr;
    }
  }
  if (type == vpiTimeQueue && !reference) {
    TALOS_RT_TRY {
      std::vector<uint64_t> times;
      {
        ContextMutexLock lock(state->context);
        talos_rt_status status = talos_rt_snapshot_future_time_queues_unlocked(
            state->context, times);
        if (status != TALOS_RT_OK) {
          setError(state,
                   status == TALOS_RT_OUT_OF_MEMORY
                       ? "could not allocate VPI time-queue snapshot"
                       : "could not inspect scheduler time queues",
                   status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
          return nullptr;
        }
        if ((state->phase == VPIPhase::StartSimulation ||
             state->phase == VPIPhase::Running) &&
            (state->context->vpiTimeCallbackActive ||
             talos_rt_current_time_queue_pending_unlocked(state->context)))
          times.insert(times.begin(), state->context->schedulerTime);
        for (const auto &[time, active, id] : state->timeCallbacks)
          times.push_back(time);
        std::sort(times.begin(), times.end());
        times.erase(std::unique(times.begin(), times.end()), times.end());
      }
      if (times.empty())
        return nullptr;
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->timeQueueItems = std::move(times);
      iterator->timeQueueIterator = true;
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH(const std::bad_alloc &) {
      setError(state, "could not allocate VPI time-queue iterator", vpiSystem);
      return nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not create VPI time-queue iterator", vpiInternal);
      return nullptr;
    }
  }
  talos_rt_design_cursor_v1 parent{};
  uint32_t sourceType = 0;
  bool sourceStatement = false;
  bool sourceClassDefinitionOrigin = false;
  bool sourceDesign = true;
  __vpiHandle *referenceHandle = nullptr;
  if (reference) {
    __vpiHandle *handle = validate(reference);
    if (!handle)
      return nullptr;
    if (!allowProtectedSource(handle, "vpi_iterate"))
      return nullptr;
    if (handle->form == VPIObjectForm::Thread)
      return type == vpiThread ? threadChildren(handle) : nullptr;
    if (handle->form == VPIObjectForm::Frame) {
      return type == vpiAutomatics ? frameAutomatics(handle) : nullptr;
    }
    if (handle->form == VPIObjectForm::ClassObject &&
        type == vpiWaitingProcesses)
      return classWaitingProcesses(handle);
    if (handle->form == VPIObjectForm::ClassObject && type == vpiMessages)
      return classMessages(handle);
    if (handle->form == VPIObjectForm::SnapshotValue) {
      if (type == vpiRange)
        return makeSemanticIterator(handle, type);
      if (type == vpiBit && handle->snapshot->integral &&
          talos::reflection::findVPITraversal(
              handle->snapshot->exactType, vpiBit,
              talos::reflection::VPITraversalMode::Iterate)) {
        TALOS_RT_TRY {
          auto iterator = std::make_unique<__vpiHandle>();
          iterator->owner = state;
          iterator->kind = VPIHandleKind::Iterator;
          iterator->iteratorType = type;
          iterator->snapshotBitIterator = true;
          iterator->cursor = handle->cursor;
          iterator->snapshot = handle->snapshot;
          copyUseRecipe(*iterator, *handle);
          return keepHandle(state, std::move(iterator));
        }
        TALOS_RT_CATCH_ALL {
          setError(state, "could not allocate copied bit iterator", vpiSystem);
          return nullptr;
        }
      }
      if (type == vpiIndex && !handle->snapshot->indexExpression &&
          handle->snapshot->parent &&
          (handle->snapshot->bitSelection || handle->snapshot->parent->array) &&
          talos::reflection::findVPITraversal(
              handle->snapshot->exactType, vpiIndex,
              talos::reflection::VPITraversalMode::Iterate)) {
        TALOS_RT_TRY {
          auto iterator = std::make_unique<__vpiHandle>();
          iterator->owner = state;
          iterator->kind = VPIHandleKind::Iterator;
          iterator->iteratorType = type;
          iterator->semanticIterator = VPISemanticIteratorKind::Indices;
          iterator->cursor = handle->cursor;
          const auto *stop = snapshotParentValue(handle, *handle->snapshot);
          for (const auto *child = handle->snapshot.get(); child->parent;) {
            const auto *parent = child->parent;
            if (!child->bitSelection && !parent->array)
              break;
            VPISelectionStep step{};
            step.semanticType = parent->semantic;
            step.selectionOrdinal = child->parentOrdinal;
            if (parent->associative)
              step.snapshotIndex = parent->indices[child->parentOrdinal];
            else
              step.index = child->bitSelection ? child->bitIndex
                           : parent->arrayLeft >= parent->arrayRight
                               ? parent->arrayLeft -
                                     static_cast<int64_t>(child->parentOrdinal)
                               : parent->arrayLeft +
                                     static_cast<int64_t>(child->parentOrdinal);
            iterator->indexItems.push_back(step);
            if (parent == stop)
              break;
            child = parent;
          }
          copyUseRecipe(*iterator, *handle);
          return keepHandle(state, std::move(iterator));
        }
        TALOS_RT_CATCH_ALL {
          setError(state, "could not allocate copied variable indices",
                   vpiSystem);
          return nullptr;
        }
      }
      if (type == vpiOperand && handle->snapshot->opType)
        return snapshotChildren(handle, type);
      const auto *edge = talos::reflection::findVPITraversal(
          handle->snapshot->exactType, type,
          talos::reflection::VPITraversalMode::Iterate);
      if (handle->snapshot->variableView && edge &&
          ((type == vpiMember &&
            (handle->snapshot->exactType == vpiUnionVar ||
             handle->snapshot->exactType == vpiStructVar)) ||
           (handle->snapshot->array &&
            (type == vpiElement || type == vpiReg || type == vpiMemoryWord))))
        return snapshotChildren(handle, type);
      return nullptr;
    }
    if (rejectUnavailableInheritanceRelation(handle, type, true))
      return nullptr;
    referenceHandle = handle;
    parent = handle->cursor;
    sourceStatement = handle->statement;
    sourceClassDefinitionOrigin = handle->classDefinitionOrigin;
    sourceDesign = handle->form == VPIObjectForm::Design;
    if (handle->form == VPIObjectForm::ClassObject) {
      if (!talos::reflection::findVPITraversal(
              vpiClassObj, static_cast<uint32_t>(type),
              talos::reflection::VPITraversalMode::Iterate))
        return nullptr;
      // Direct builtins carry their semantic type instead of an executable
      // class descriptor. Their canonical typespec owns immutable inventory,
      // including mailbox type parameters. Legacy images may omit that index.
      if (handle->semanticCursor.offset) {
        auto status = talos_rt_cached_vpi_semantic_class_typespec(
            state->context, handle->semanticCursor, &parent);
        if (status == TALOS_RT_EOF)
          return nullptr;
        if (status != TALOS_RT_OK) {
          setError(state, "builtin class VPI typespec lookup failed",
                   vpiInternal);
          return nullptr;
        }
      }
      // The specialization owns the immutable member inventory. The iterator
      // retains a weak receiver recipe for automatic members only.
      sourceDesign = true;
    }
    sourceType = handle->exactVpiType;
    if (sourceType == 0 && talos_rt_cached_vpi_type(state->context, parent,
                                                    &sourceType) != TALOS_RT_OK)
      return nullptr;
    if (type == vpiPortInst &&
        (sourceType == vpiNetBit || sourceType == vpiRegBit)) {
      // 37.16 requires all connected ports/bits of the underlying object.
      // Returning just a source expression's owning port loses other uses
      // and cannot represent the corresponding bits of vector ports.
      setError(state, "selected port connectivity is not yet available",
               vpiNotice);
      return nullptr;
    }
    if (sourceType == vpiNamedEvent && type == vpiWaitingProcesses)
      return namedEventWaitingProcesses(handle);
    if (type == vpiIndex && sourceType != vpiVarSelect &&
        !isSourceSelection(handle) &&
        (handle->form == VPIObjectForm::Indexed ||
         handle->form == VPIObjectForm::Design)) {
      const auto *edge = talos::reflection::findVPITraversal(
          sourceType, vpiIndex, talos::reflection::VPITraversalMode::Iterate);
      if (!edge || !supportsIndexQuery(handle, sourceType))
        return nullptr;
      TALOS_RT_TRY {
        std::vector<VPISelectionStep> memberSteps;
        const std::vector<VPISelectionStep> *sourceSteps =
            &handle->selectionSteps;
        size_t first = 0;
        if (handle->form == VPIObjectForm::Design) {
          if (!staticArrayMemberIndexSteps(handle, memberSteps))
            return nullptr;
          sourceSteps = &memberSteps;
        } else {
          first = sourceType == vpiNetBit || sourceType == vpiRegBit
                      ? 0
                      : indexedParentPrefixCount(handle);
          for (size_t position = first; position != sourceSteps->size();
               ++position)
            if ((*sourceSteps)[position].memberSelection)
              first = position + 1;
        }
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->semanticIterator = VPISemanticIteratorKind::Indices;
        iterator->cursor = handle->cursor;
        iterator->semanticCursor = handle->semanticCursor;
        iterator->exactVpiType = sourceType;
        iterator->indexItems.reserve(sourceSteps->size() - first);
        for (size_t index = sourceSteps->size(); index != first;)
          iterator->indexItems.push_back((*sourceSteps)[--index]);
        copyUseRecipe(*iterator, *handle);
        return keepHandle(state, std::move(iterator));
      }
      TALOS_RT_CATCH_ALL {
        setError(state, "could not allocate VPI index iterator", vpiSystem);
        return nullptr;
      }
    }
  } else if (talos_rt_cached_design_root(state->context, &parent) !=
             TALOS_RT_OK) {
    return nullptr;
  }
  if (reference && sourceDesign && sourceType == vpiTchk && type == vpiExpr)
    return iterateTimingCheckArguments(referenceHandle);
  const bool classSource =
      sourceType == vpiClassObj || sourceType == vpiClassTypespec;
  // A lexical typespec shares the declarations in its exact ClassDefn;
  // inherited source formals belong to the separate base type occurrence.
  const bool lexicalParameters =
      type == vpiParameter && sourceType == vpiClassTypespec &&
      referenceHandle &&
      (sourceInheritanceCapabilities(referenceHandle) &
       TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC);
  const bool classInventory =
      classSource && !lexicalParameters &&
      (type == vpiVariables || type == vpiMethods || type == vpiNamedEvent ||
       type == vpiNamedEventArray || type == vpiParameter || type == vpiReg ||
       type == vpiRegArray || type == vpiMemory);
  const bool interfaceInventory =
      type == vpiVirtualInterfaceVar &&
      talos::reflection::findVPITraversal(
          sourceType, vpiVirtualInterfaceVar,
          talos::reflection::VPITraversalMode::Iterate);
  if (reference && (classInventory || interfaceInventory)) {
    TALOS_RT_TRY {
      std::vector<VPIRelationRange> ranges;
      std::set<uint64_t> visited;
      bool foundVariableGroup = false;
      auto scope = parent;
      while (visited.insert(scope.offset).second) {
        bool isProtected = false;
        if (!fixedProtectionFor(state, scope, isProtected) || isProtected)
          break;
        VPIRelationRange range{};
        uint32_t memberSelector =
            type == vpiVirtualInterfaceVar ? vpiVariables : type;
        if (talos_rt_cached_vpi_relation_range(state->context, scope,
                                               memberSelector, true,
                                               &range) == TALOS_RT_OK) {
          if (type != vpiVirtualInterfaceVar)
            ranges.push_back(range);
          else {
            foundVariableGroup = true;
            for (uint64_t index = 0; index != range.count; ++index) {
              __vpiHandle member;
              member.owner = state;
              bool statement = false;
              if (talos_rt_cached_vpi_relation_target(
                      state->context, range.first + index, &member.cursor,
                      &member.exactVpiType, &statement) != TALOS_RT_OK)
                return nullptr;
              if (statement)
                continue;
              talos_rt_design_cursor_v1 semantic{};
              if (member.exactVpiType == vpiVirtualInterfaceVar ||
                  (member.exactVpiType == vpiArrayVar &&
                   semanticCursorFor(&member, semantic) &&
                   isVirtualInterfaceSequence(&member, semantic)))
                ranges.push_back({range.first + index, 1});
            }
          }
        }
        if (!classSource)
          break;
        VPIRelationRange base{};
        if (talos_rt_cached_vpi_relation_range(
                state->context, scope, vpiExtends, false, &base) != TALOS_RT_OK)
          break;
        uint32_t baseType = 0;
        bool statement = false;
        if (talos_rt_cached_vpi_relation_target(state->context, base.first,
                                                &scope, &baseType,
                                                &statement) != TALOS_RT_OK ||
            baseType != vpiClassTypespec || statement)
          return nullptr;
      }
      if (!ranges.empty()) {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->relationIterator = true;
        iterator->relationRange = ranges.front();
        iterator->relationRanges = std::move(ranges);
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
        return keepHandle(state, std::move(iterator));
      }
      if (classSource || !interfaceInventory || foundVariableGroup)
        return nullptr;
      // The variable index is optional in older valid images. Preserve the
      // direct selector and physical-child paths when it is absent.
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI declaration iterator", vpiSystem);
      return nullptr;
    }
  }
  if (reference &&
      (sourceType == vpiNet || sourceType == vpiBitNet ||
       sourceType == vpiNetBit) &&
      (type == vpiDriver || type == vpiLocalDriver || type == vpiLoad ||
       type == vpiLocalLoad)) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      auto status = selectedNetConnections(referenceHandle, type,
                                           iterator->connectionItems);
      if (status == TALOS_RT_EOF)
        return nullptr;
      if (status != TALOS_RT_OK) {
        setError(state, "could not resolve selected net connections",
                 status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
        return nullptr;
      }
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->connectionIterator = true;
      copyUseRecipe(*iterator, *referenceHandle);
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate net connection iterator", vpiSystem);
      return nullptr;
    }
  }
  if (reference && type == vpiUse &&
      (sourceDesign ||
       (referenceHandle->form == VPIObjectForm::Indexed &&
        (sourceType == vpiNetBit || sourceType == vpiRegBit)))) {
    TALOS_RT_TRY {
      std::vector<VPIRelationRange> ranges;
      bool selected = isSourceSelection(referenceHandle) ||
                      referenceHandle->form == VPIObjectForm::Indexed;
      auto status = selected ? selectedUseRanges(referenceHandle, ranges)
                             : talos_rt_cached_vpi_expression_use_ranges(
                                   state->context, parent, ranges);
      if (status == TALOS_RT_OK) {
        auto iterator = std::make_unique<__vpiHandle>();
        iterator->owner = state;
        iterator->kind = VPIHandleKind::Iterator;
        iterator->iteratorType = type;
        iterator->relationIterator = true;
        iterator->relationRange = ranges.front();
        iterator->relationRanges = std::move(ranges);
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
        return keepHandle(state, std::move(iterator));
      }
      if (selected && status == TALOS_RT_EOF)
        return nullptr;
      if (status != TALOS_RT_EOF) {
        setError(state, "could not resolve expression uses",
                 status == TALOS_RT_OUT_OF_MEMORY ? vpiSystem : vpiInternal);
        return nullptr;
      }
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate expression-use iterator", vpiSystem);
      return nullptr;
    }
  }
  VPIRelationRange range{};
  talos_rt_status relationStatus = TALOS_RT_EOF;
  // IEEE 1800-2023 37.10 and 37.20: vpiMemory returns array variables.
  // Reuse the existing inventory for packages (including $unit), interfaces,
  // and programs that have no explicit vpiMemory group.
  const bool projectMemoryInventory =
      type == vpiMemory &&
      talos::reflection::vpiObjectSetContains(
          talos::reflection::VPIObjectSetID::EarlyNonModuleMemoryInstances,
          sourceType);
  uint32_t storageSelector = static_cast<uint32_t>(type);
  bool relationElementSelector =
      reference &&
      relationElementSelectorForIteration(
          sourceType, static_cast<uint32_t>(type), storageSelector);
  if (reference && relationElementSelector) {
    __vpiHandle *source = referenceHandle;
    const auto *access = source ? talos::reflection::findVPIIndexedAccess(
                                      source->form == VPIObjectForm::Indexed
                                          ? source->selectionRootType
                                          : sourceType)
                                : nullptr;
    if (access && access->accessKind ==
                      talos::reflection::VPIIndexedAccessKind::RelationElement)
      if (vpiHandle semantic = makeSemanticIterator(source, type))
        return semantic;
  }
  if (!reference || sourceDesign) {
    bool projectedAttributes = reference && type == vpiAttribute &&
                               sourceType == vpiOperation &&
                               referenceHandle->matchOccurrence.offset;
    if (reference && (type == vpiMatchItem || projectedAttributes) &&
        referenceHandle->matchOccurrence.offset)
      parent = referenceHandle->matchOccurrence;
    relationStatus = talos_rt_cached_vpi_relation_range(
        state->context, parent,
        relationElementSelector ? storageSelector : static_cast<uint32_t>(type),
        true, &range);
    if (projectMemoryInventory && relationStatus == TALOS_RT_EOF)
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, vpiRegArray, true, &range);
    if (projectedAttributes && relationStatus == TALOS_RT_EOF) {
      parent = referenceHandle->cursor;
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, vpiAttribute, true, &range);
    }
  } else {
    __vpiHandle *source = referenceHandle;
    const auto *access =
        source
            ? talos::reflection::findVPIIndexedAccess(source->selectionRootType)
            : nullptr;
    if (source && source->form == VPIObjectForm::Indexed && access &&
        access->accessKind ==
            talos::reflection::VPIIndexedAccessKind::RelationElement &&
        relationElementSelector) {
      relationStatus = talos_rt_cached_vpi_relation_range(
          state->context, parent, storageSelector, true, &range);
      uint64_t remaining = source->info.bit_width;
      uint64_t prefix = source->selectionBitOffset;
      if (relationStatus == TALOS_RT_OK &&
          (remaining == 0 || prefix > range.count / remaining ||
           prefix * remaining > range.count ||
           remaining > range.count - prefix * remaining))
        relationStatus = TALOS_RT_INVALID_DESIGN;
      if (relationStatus == TALOS_RT_OK) {
        range.first += prefix * remaining;
        range.count = remaining;
      }
    }
  }
  if (relationStatus == TALOS_RT_OK) {
    TALOS_RT_TRY {
      auto iterator = std::make_unique<__vpiHandle>();
      iterator->owner = state;
      iterator->kind = VPIHandleKind::Iterator;
      iterator->iteratorType = type;
      iterator->relationIterator = true;
      iterator->relationRange = range;
      if (reference) {
        copyUseRecipe(*iterator, *referenceHandle);
        iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
      }
      return keepHandle(state, std::move(iterator));
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "could not allocate VPI relation iterator", vpiSystem);
      return nullptr;
    }
  }
  if (relationStatus != TALOS_RT_EOF)
    return nullptr;
  if (reference) {
    __vpiHandle *source = referenceHandle;
    if (!source)
      return nullptr;
    if (vpiHandle semantic = makeSemanticIterator(source, type))
      return semantic;
  }
  if (reference && sourceType == 0)
    return nullptr;
  const auto *edge = talos::reflection::findVPITraversal(
      sourceType, projectMemoryInventory ? vpiRegArray : type,
      talos::reflection::VPITraversalMode::Iterate);
  // Physical children implement only generated direct-child relations.
  // Cross-references (for example imports) require explicit targets even if
  // a physical child happens to have a compatible kind. NULL-root discovery
  // remains defined by the generated root target set.
  if (!edge || edge->statementContainment ||
      (reference && (!sourceDesign ||
                     edge->automaticRelation !=
                         talos::reflection::VPIAutomaticRelation::DirectChild)))
    return nullptr;
  talos_rt_design_cursor_v1 cursor{};
  talos_rt_status status =
      talos_rt_cached_design_child(state->context, parent, &cursor);
  if (status == TALOS_RT_OK)
    status = findMatchingDesignObject(state, cursor, edge->targets, &cursor);
  if (status != TALOS_RT_OK)
    return nullptr;
  TALOS_RT_TRY {
    auto iterator = std::make_unique<__vpiHandle>();
    iterator->owner = state;
    iterator->kind = VPIHandleKind::Iterator;
    iterator->iteratorType = type;
    iterator->designIterator = true;
    iterator->requestedTargets = edge->targets;
    iterator->cursor = cursor;
    if (reference) {
      iterator->hasUse = true;
      iterator->useCursor = parent;
      iterator->useType = sourceType;
      iterator->useStatement = sourceStatement;
      iterator->useClassDefinitionOrigin = sourceClassDefinitionOrigin;
      iterator->classDefinitionOrigin = sourceClassDefinitionOrigin;
    }
    return keepHandle(state, std::move(iterator));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI iterator", vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_scan(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *iterator = validate(opaque, VPIHandleKind::Iterator);
  if (!iterator)
    return nullptr;
  if (iterator->snapshotBitIterator) {
    if (iterator->next == iterator->snapshot->bitWidth) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    uint64_t ordinal = iterator->next++;
    auto selected = iterator->snapshot;
    while (selected->array && !selected->children.empty()) {
      const uint64_t width = selected->children.front()->bitWidth;
      if (!width || ordinal / width >= selected->children.size()) {
        setError(iterator->owner, "invalid copied packed array width",
                 vpiInternal);
        iterator->owner->handles.erase(iterator->token);
        return nullptr;
      }
      const auto *child = selected->children[ordinal / width];
      ordinal %= width;
      selected = std::shared_ptr<const VPISnapshotValue>(selected, child);
    }
    if (!selected->bitSelection) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, selected->semantic, info))
        return nullptr;
      const bool ranged =
          (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
      const int64_t left = ranged ? info.range_left : selected->bitWidth - 1;
      const int64_t right = ranged ? info.range_right : 0;
      const int64_t index = left >= right
                                ? left - static_cast<int64_t>(ordinal)
                                : left + static_cast<int64_t>(ordinal);
      selected = snapshotBitSelection(iterator, selected, index);
    }
    vpiHandle result =
        selected ? makeSnapshotHandle(iterator->owner, iterator->cursor,
                                      std::move(selected))
                 : nullptr;
    if (!result)
      iterator->owner->handles.erase(iterator->token);
    return result;
  }
  if (iterator->snapshotIterator) {
    if (iterator->next == iterator->snapshotItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    vpiHandle result =
        makeSnapshotHandle(iterator->owner, iterator->cursor,
                           iterator->snapshotItems[iterator->next++]);
    if (!result)
      iterator->owner->handles.erase(iterator->token);
    return result;
  }
  if (iterator->threadIterator) {
    while (iterator->next != iterator->threadItems.size()) {
      const uint64_t token = iterator->threadItems[iterator->next++];
      if (!threadIsLive(iterator->owner, token))
        continue;
      VPIState *state = iterator->owner;
      const uintptr_t iteratorToken = iterator->token;
      vpiHandle result = makeThreadHandle(state, token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->callbackIterator) {
    while (iterator->next != iterator->items.size()) {
      const bool valueChange =
          iterator->next >= static_cast<size_t>(iterator->integralValue);
      uint64_t id = iterator->items[iterator->next++].offset;
      if (valueChange ? iterator->owner->valueChanges.find(id) != nullptr
                      : iterator->owner->callbacks.find(id) !=
                            iterator->owner->callbacks.end()) {
        VPIState *state = iterator->owner;
        const uintptr_t iteratorToken = iterator->token;
        vpiHandle result = valueChange
                               ? makeValueChangeCallbackHandle(state, id, true)
                               : makeCallbackHandle(state, id, true);
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->systemTfIterator) {
    while (iterator->next != iterator->items.size()) {
      uint64_t id = iterator->items[iterator->next++].offset;
      if (iterator->owner->systemTfs.find(id) !=
          iterator->owner->systemTfs.end()) {
        VPIState *state = iterator->owner;
        const uintptr_t iteratorToken = iterator->token;
        vpiHandle result = makeSystemTfHandle(state, id);
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
    }
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  if (iterator->interModPathIterator) {
    if (iterator->next == iterator->interModPathEndpoints.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    vpiHandle result = makeInterModPathEndpointHandle(
        state, iterator->interModPathEndpoints[iterator->next++]);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->timeQueueIterator) {
    if (iterator->next == iterator->timeQueueItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    vpiHandle result =
        makeTimeQueueHandle(state, iterator->timeQueueItems[iterator->next++]);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->semanticIterator != VPISemanticIteratorKind::None) {
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    if (iterator->semanticIterator == VPISemanticIteratorKind::Indices) {
      if (iterator->next == iterator->indexItems.size()) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      const size_t reverseOrdinal = iterator->next++;
      const VPISelectionStep &step = iterator->indexItems[reverseOrdinal];
      vpiHandle result =
          step.associativeKey
              ? makeSnapshotHandle(state, iterator->cursor,
                                   step.associativeKey->expression)
          : step.snapshotIndex
              ? makeSnapshotHandle(state, iterator->cursor,
                                   std::shared_ptr<const VPISnapshotValue>(
                                       iterator->snapshot, step.snapshotIndex))
              : makeSemanticObjectHandle(state, VPIObjectForm::IntegralConstant,
                                         iterator->cursor, step.semanticType,
                                         step.selectionOrdinal, vpiConstant,
                                         step.index);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::Ranges) {
      if (iterator->semanticCursor.offset == 0) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
          !isDimensionForVPIObject(iterator->exactVpiType, info.kind,
                                   info.flags,
                                   iterator->suppressSemanticDimension)) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      talos_rt_design_cursor_v1 current = iterator->semanticCursor;
      talos_rt_design_cursor_v1 element{};
      if (semanticElement(iterator, current, element)) {
        talos_rt_design_semantic_type_info_v1 elementInfo{};
        if (talos_rt_cached_design_semantic_type_info(
                state->context, element, &elementInfo) == TALOS_RT_OK &&
            isDimensionForVPIObject(iterator->exactVpiType, elementInfo.kind,
                                    elementInfo.flags))
          iterator->semanticCursor = element;
        else
          iterator->semanticCursor = {};
      } else {
        iterator->semanticCursor = {};
      }
      vpiHandle result = nullptr;
      bool liveRange = false;
      // IEEE 1800-2023 37.22 detail 1: an array variable's leftmost dynamic
      // or queue range is [0:n-1] for its current size; associative ranges
      // and ranges obtained from a typespec are empty. A deeper dynamic or
      // queue range has no single size (each element sizes it separately),
      // and Talos reports it empty too.
      if (iterator->next++ == 0 && iterator->useType == vpiRegArray) {
        talos_rt_design_semantic_type_info_v1 dimension{};
        if (semanticTypeInfo(iterator, current, dimension) &&
            (dimension.kind == TALOS_RT_DESIGN_SEMANTIC_DYNAMIC_ARRAY ||
             dimension.kind == TALOS_RT_DESIGN_SEMANTIC_QUEUE)) {
          liveRange = true;
          vpiHandle use = makeUseHandle(iterator);
          if (auto *source = findHandle(use))
            result = makeLiveArrayRange(source, current);
          state->handles.erase(reinterpret_cast<uintptr_t>(use));
        }
      }
      if (!liveRange)
        result =
            makeSemanticObjectHandle(state, VPIObjectForm::Range,
                                     iterator->cursor, current, 0, vpiRange);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator ==
        VPISemanticIteratorKind::LiveInterfaceElements) {
      if (iterator->next == iterator->liveArraySelections.size()) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      vpiHandle result =
          source ? makeInterfaceSelectionHandle(
                       source,
                       source->form == VPIObjectForm::Indexed
                           ? source->selectionRootType
                           : static_cast<uint32_t>(vpiTypeForHandle(source)),
                       iterator->liveArraySelections[iterator->next++])
                 : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(use));
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::FlatElements) {
      if (iterator->next == iterator->flatMemberCount) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      VPIFixedArrayShape shape;
      vpiHandle result =
          source && flatIteratorShape(source, iterator->iteratorType, shape)
              ? makeFlatArrayElement(source, iterator->next++, shape)
              : nullptr;
      state->handles.erase(reinterpret_cast<uintptr_t>(use));
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::Elements) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
          (info.kind != TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
           info.kind != TALOS_RT_DESIGN_SEMANTIC_UNPACKED_ARRAY &&
           !((info.kind == TALOS_RT_DESIGN_SEMANTIC_BIT ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_LOGIC ||
              info.kind == TALOS_RT_DESIGN_SEMANTIC_REG) &&
             (info.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0))) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      uint64_t ordinal = 0, extent = 0;
      if (!sourceIndexOrdinal(info.range_left, info.range_right,
                              info.range_left, ordinal, extent) ||
          iterator->next >= extent) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      const uint64_t position = iterator->next++;
      __int128 index = info.range_left >= info.range_right
                           ? static_cast<__int128>(info.range_left) - position
                           : static_cast<__int128>(info.range_left) + position;
      if (index < INT32_MIN || index > INT32_MAX) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      PLI_INT32 selected = static_cast<PLI_INT32>(index);
      vpiHandle result = source ? handleByIndices(use, 1, &selected) : nullptr;
      if (source)
        state->handles.erase(source->token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    if (iterator->semanticIterator == VPISemanticIteratorKind::ObjectMembers) {
      talos_rt_design_semantic_type_info_v1 info{};
      if (!semanticTypeInfo(iterator, iterator->semanticCursor, info)) {
        state->handles.erase(iteratorToken);
        return nullptr;
      }
      uint32_t edgeIndex = 0;
      talos_rt_design_semantic_type_edge_v1 edge{};
      do {
        if (iterator->next >= info.edge_count) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        edgeIndex = static_cast<uint32_t>(iterator->next++);
        if (!semanticEdge(iterator, iterator->semanticCursor, edgeIndex,
                          edge)) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        if (edge.role == TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER) {
          talos_rt_design_semantic_type_info_v1 child{};
          if (!semanticTypeInfo(iterator, edge.child, child)) {
            state->handles.erase(iteratorToken);
            return nullptr;
          }
          // A tagged void variant has a TypespecMember but contains no
          // variable. Its normalized i1 placeholder is never exposed as a
          // BitVar.
          if (child.kind == TALOS_RT_DESIGN_SEMANTIC_VOID)
            continue;
          break;
        }
      } while (true);
      vpiHandle use = makeUseHandle(iterator);
      __vpiHandle *source = findHandle(use);
      vpiHandle result =
          source ? handleByAggregateMember(source, edgeIndex) : nullptr;
      if (source)
        state->handles.erase(source->token);
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(iterator, iterator->semanticCursor, info) ||
        iterator->next >= info.edge_count) {
      state->handles.erase(iteratorToken);
      return nullptr;
    }
    talos_rt_design_semantic_type_edge_v1 edge{};
    uint32_t edgeIndex = static_cast<uint32_t>(iterator->next++);
    if (!semanticEdge(iterator, iterator->semanticCursor, edgeIndex, edge) ||
        edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER) {
      state->handles.erase(iteratorToken);
      return nullptr;
    }
    vpiHandle result = makeSemanticObjectHandle(
        state, VPIObjectForm::TypespecMember, iterator->cursor,
        iterator->semanticCursor, edgeIndex, vpiTypespecMember);
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->localIterator) {
    VPIState *state = iterator->owner;
    if (iterator->next == iterator->localItems.size()) {
      state->handles.erase(iterator->token);
      return nullptr;
    }
    return makeFrameLocalHandle(state, iterator->frameActivation,
                                iterator->localItems[iterator->next++]);
  }
  if (iterator->connectionIterator) {
    if (iterator->next == iterator->connectionItems.size()) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    const auto &target = iterator->connectionItems[iterator->next++];
    auto result = makeHandle(iterator->owner, target.cursor, target.kind,
                             target.statement);
    if (auto *object = findHandle(result)) {
      if (target.assignmentOffset != UINT64_MAX) {
        object->form = VPIObjectForm::ContAssignBit;
        object->assignmentOffset = target.assignmentOffset;
      }
    }
    return result;
  }
  if (iterator->relationIterator) {
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    __vpiHandle source;
    source.owner = state;
    source.cursor = iterator->useCursor;
    source.exactVpiType = iterator->useType;
    source.classDefinitionOrigin = iterator->classDefinitionOrigin;
    source.dynamicObject = iterator->dynamicObject;
    source.dynamicIdentity = iterator->dynamicIdentity;
    source.frameActivation = iterator->frameActivation;
    source.localDeclarationID = iterator->localDeclarationID;
    source.expressionFrameActivation = iterator->expressionFrameActivation;
    for (;;) {
      if (iterator->flatMemberCursor.offset != 0) {
        vpiHandle array = makeRelatedHandle(&source, iterator->flatMemberCursor,
                                            iterator->flatMemberType, false);
        __vpiHandle *arrayHandle = findHandle(array);
        VPIFixedArrayShape shape;
        vpiHandle result = nullptr;
        if (arrayHandle && !iterator->liveArraySelections.empty())
          result = makeInterfaceSelectionHandle(
              arrayHandle, iterator->flatMemberType,
              iterator->liveArraySelections[iterator->flatMemberNext++]);
        else if (arrayHandle && fixedArrayShape(arrayHandle, shape))
          result = makeFlatArrayElement(arrayHandle, iterator->flatMemberNext++,
                                        shape);
        state->handles.erase(reinterpret_cast<uintptr_t>(array));
        if (iterator->flatMemberNext == iterator->flatMemberCount) {
          iterator->flatMemberCursor = {};
          iterator->liveArraySelections.clear();
        }
        if (!result)
          state->handles.erase(iteratorToken);
        return result;
      }
      if (iterator->next == iterator->relationRange.count) {
        if (++iterator->relationRangeIndex < iterator->relationRanges.size()) {
          iterator->relationRange =
              iterator->relationRanges[iterator->relationRangeIndex];
          iterator->next = 0;
          continue;
        }
        iterator->owner->handles.erase(iterator->token);
        return nullptr;
      }
      talos_rt_design_cursor_v1 target{};
      uint32_t targetType = 0;
      bool targetIsStatement = false;
      talos_rt_status status = talos_rt_cached_vpi_relation_target(
          iterator->owner->context,
          iterator->relationRange.first + iterator->next, &target, &targetType,
          &targetIsStatement);
      if (status != TALOS_RT_OK) {
        VPIState *state = iterator->owner;
        state->handles.erase(iterator->token);
        setError(state, "VPI relation target lookup failed", vpiInternal);
        return nullptr;
      }
      ++iterator->next;
      if (!iterator->relationRanges.empty() &&
          iterator->iteratorType == vpiMethods) {
        VPIClassMemberBinding member{};
        if (talos_rt_cached_vpi_class_member(iterator->owner->context, target,
                                             &member) == TALOS_RT_OK) {
          TALOS_RT_TRY {
            if (!iterator->seenClassMethods
                     .emplace(reinterpret_cast<const char *>(member.name),
                              member.nameSize)
                     .second)
              continue;
          }
          TALOS_RT_CATCH_ALL {
            VPIState *state = iterator->owner;
            state->handles.erase(iterator->token);
            setError(state, "could not track inherited VPI methods", vpiSystem);
            return nullptr;
          }
        }
      }
      vpiHandle result =
          makeRelatedHandle(&source, target, targetType, targetIsStatement);
      if (result && !iterator->relationRanges.empty() &&
          iterator->iteratorType == vpiVirtualInterfaceVar &&
          targetType == vpiArrayVar) {
        auto *array = findHandle(result);
        iterator->liveArraySelections.clear();
        bool hasShape = array && collectInterfaceArraySelections(
                                     array, iterator->liveArraySelections);
        state->handles.erase(reinterpret_cast<uintptr_t>(result));
        if (!hasShape) {
          state->handles.erase(iteratorToken);
          return nullptr;
        }
        if (iterator->liveArraySelections.empty())
          continue;
        iterator->flatMemberCursor = target;
        iterator->flatMemberType = targetType;
        iterator->flatMemberNext = 0;
        iterator->flatMemberCount = iterator->liveArraySelections.size();
        continue;
      }
      if (!result)
        state->handles.erase(iteratorToken);
      return result;
    }
  }
  if (iterator->designIterator) {
    if (iterator->cursor.offset == 0) {
      iterator->owner->handles.erase(iterator->token);
      return nullptr;
    }
    talos_rt_design_cursor_v1 current = iterator->cursor;
    talos_rt_design_cursor_v1 candidate{};
    talos_rt_status status = talos_rt_cached_design_sibling(
        iterator->owner->context, current, &candidate);
    if (status == TALOS_RT_OK)
      status = findMatchingDesignObject(iterator->owner, candidate,
                                        iterator->requestedTargets, &candidate);
    if (status == TALOS_RT_OK)
      iterator->cursor = candidate;
    else
      iterator->cursor = {};
    VPIState *state = iterator->owner;
    const uintptr_t iteratorToken = iterator->token;
    if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
      state->handles.erase(iteratorToken);
      setError(state, "VPI design iterator lookup failed", vpiInternal);
      return nullptr;
    }
    uint32_t targetType = 0;
    if (talos_rt_cached_vpi_type(state->context, current, &targetType) !=
        TALOS_RT_OK) {
      state->handles.erase(iteratorToken);
      setError(state, "VPI design iterator target type lookup failed",
               vpiInternal);
      return nullptr;
    }
    vpiHandle result = makeHandle(
        state, current, targetType, false,
        talos::runtime::hasClassDefinitionValueOrigin(
            iterator->useType, iterator->classDefinitionOrigin, targetType));
    if (!result)
      state->handles.erase(iteratorToken);
    return result;
  }
  if (iterator->next == iterator->items.size()) {
    iterator->owner->handles.erase(iterator->token);
    return nullptr;
  }
  VPIState *state = iterator->owner;
  const uintptr_t iteratorToken = iterator->token;
  vpiHandle result = makeHandle(state, iterator->items[iterator->next++]);
  if (!result)
    state->handles.erase(iteratorToken);
  return result;
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_multi(PLI_INT32 type,
                                                       vpiHandle first,
                                                       vpiHandle second, ...) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  __vpiHandle *firstHandle = findHandle(first);
  __vpiHandle *secondHandle = findHandle(second);
  if (type != vpiInterModPath || !firstHandle || !secondHandle)
    return nullptr;
  if (!allowProtectedSource(firstHandle, "vpi_handle_multi") ||
      !allowProtectedSource(secondHandle, "vpi_handle_multi"))
    return nullptr;
  if (firstHandle->kind != VPIHandleKind::Object ||
      secondHandle->kind != VPIHandleKind::Object ||
      (firstHandle->form != VPIObjectForm::Design &&
       firstHandle->form != VPIObjectForm::Indexed) ||
      (secondHandle->form != VPIObjectForm::Design &&
       secondHandle->form != VPIObjectForm::Indexed) ||
      (vpiTypeForHandle(firstHandle) != vpiPort &&
       vpiTypeForHandle(firstHandle) != vpiPortBit) ||
      (vpiTypeForHandle(secondHandle) != vpiPort &&
       vpiTypeForHandle(secondHandle) != vpiPortBit)) {
    setError(state, "VPI intermodule path requires port or port-bit handles");
    return nullptr;
  }
  TALOS_RT_TRY {
    std::vector<VPIInterModPathEndpoint> ports{
        interModPathEndpointFor(*firstHandle),
        interModPathEndpointFor(*secondHandle)};
    if (sameInterModPathEndpoint(ports[0], ports[1])) {
      setError(state, "VPI intermodule path requires distinct endpoints");
      return nullptr;
    }
    talos_rt_design_info_v1 firstInfo{};
    talos_rt_design_info_v1 secondInfo{};
    if (!infoFor(firstHandle, firstInfo) || !infoFor(secondHandle, secondInfo))
      return nullptr;
    if (firstInfo.kind != TALOS_RT_DESIGN_RECORD_PORT ||
        secondInfo.kind != TALOS_RT_DESIGN_RECORD_PORT ||
        firstInfo.bit_width == 0 ||
        firstInfo.bit_width != secondInfo.bit_width ||
        (firstInfo.capabilities & TALOS_RT_DESIGN_CAP_PORT_OUTPUT) == 0 ||
        (secondInfo.capabilities & TALOS_RT_DESIGN_CAP_PORT_INPUT) == 0) {
      setError(
          state,
          "VPI intermodule path requires same-width output and input ports");
      return nullptr;
    }
    return makeInterModPathHandle(state, ports);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI intermodule-path endpoints",
             vpiSystem);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_index(vpiHandle object,
                                                          PLI_INT32 index) {
  VPICallScope vpiCallScope;
  return handleByIndices(object, 1, &index);
}

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_handle_by_multi_index(
    vpiHandle object, PLI_INT32 count, PLI_INT32 *indices) {
  VPICallScope vpiCallScope;
  return handleByIndices(object, count, indices);
}
