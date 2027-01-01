//===- VPI.cpp - Single-context IEEE VPI compatibility shim ---------------===//
//
// Handle object model: VPIState, handle table, error reporting, call scope,
// handle creation and liveness pruning,
// vpi_compare_objects/release_handle/chk_error.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "VPIHandleToken.h"

#include <cmath>
#include <new>

using namespace talos::runtime::vpi;

// VPI is callable from the simulation thread (startup, callbacks, and
// reentrant DPI on that thread), and from a thread acting for a simulation
// that waits inside a callback (ActingThread). A process-global binding would
// authorize debugger transport/signal threads at any time and race callback
// scratch state.
// The indirection lets context destruction on another thread atomically revoke
// the simulation thread's binding before freeing the context-owned state.
// activeSlotOwner keeps the thread's slot alive; readers use the plain pointer,
// which, unlike a thread_local with a destructor, needs no initialization check.
thread_local std::shared_ptr<VPIActiveSlot> vpi::activeSlotOwner;
thread_local VPIActiveSlot *vpi::activeSlot = nullptr;
// Cross-thread VPI compatibility extension: cocotb's bridge runs Python on
// another thread while the simulation thread waits inside a VPI callback, and
// that thread calls VPI. A thread with no simulation of its own acts, for the
// length of one VPI call (ActingThread), for the one simulation inside an
// application callback (claimWaitingState).
thread_local VPIState *vpi::actingState = nullptr;

namespace {

std::atomic<uintptr_t> nextHandleToken{1};

std::mutex liveStatesMutex;
VPILiveState *firstLiveState = nullptr;

} // namespace

VPILiveState::VPILiveState(VPIState *state) : state(state) {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  next = firstLiveState;
  if (next)
    next->previous = this;
  firstLiveState = this;
}

VPILiveState::~VPILiveState() {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  (previous ? previous->next : firstLiveState) = next;
  if (next)
    next->previous = previous;
}

namespace {

/// Claims, for a thread with no simulation of its own, the simulation it may
/// act for: the only one in the process inside an application callback, if
/// no other thread acts for it. The simulation thread waits in the callback
/// until the call returns (the extension's contract), so the state outlives
/// the claim, which ActingThread releases.
VPIState *claimWaitingState() {
  std::lock_guard<std::mutex> lock(liveStatesMutex);
  VPIState *found = nullptr;
  for (VPILiveState *live = firstLiveState; live; live = live->next) {
    if (!live->state->applicationCallbacks.load(std::memory_order_acquire))
      continue;
    if (found)
      return nullptr;
    found = live->state;
  }
  if (!found || found->acting.exchange(true, std::memory_order_acquire))
    return nullptr;
  return found;
}

} // namespace

void vpi::setError(VPIState *state, const char *message, int level,
                   const char *code) {
  if (!state)
    return;
  // The level comes first, so that an error whose text cannot be stored,
  // such as an allocation failure, is still reported.
  state->errorLevel = level;
  TALOS_RT_TRY {
    state->errorMessage = message ? message : "VPI error";
    state->errorCode = code;
  }
  TALOS_RT_CATCH_ALL {
    state->errorMessage.clear();
    state->errorCode.clear();
  }
}

bool vpi::isSystemTfName(std::string_view name) noexcept {
  return name.size() > 1 && name.front() == '$' &&
         std::all_of(name.begin() + 1, name.end(), [](unsigned char c) {
           return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '_' || c == '$';
         });
}

namespace {

// Only the VPI owner thread mutates its handle registry. Collection may run
// on another lane, so use its existing atomic collection counter to defer
// reclamation until the next outer VPI call. Never acquire the transaction
// lock from inside the collector, or erase a handle borrowed by a nested call.
void pruneDynamicHandles(VPIState *state) {
  if (!state->hasDynamicHandles || state->callDepth || state->callbackDepth)
    return;
  talos_rt_gc_statistics_v1 statistics{};
  if (talos_rt_v1_gc_statistics(state->context, &statistics) != TALOS_RT_OK ||
      statistics.collection_count == state->lastClassCollection)
    return;
  ManagedExecutionScope managed(state->context);
  if (managed.getStatus() != TALOS_RT_OK || !managed.getLane())
    return;
  // Entering the lane may have waited for another collection. Snapshot only
  // after entry, so a later collection always causes another pruning pass.
  if (talos_rt_v1_gc_statistics(state->context, &statistics) != TALOS_RT_OK)
    return;
  state->hasDynamicHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    const __vpiHandle &handle = *entry->second;
    if (handle.dynamicObject &&
        !dynamicHandleIsLive(handle, managed.getLane())) {
      entry = state->handles.erase(entry);
      continue;
    }
    state->hasDynamicHandles |= handle.dynamicObject != nullptr;
    ++entry;
  }
  state->lastClassCollection = statistics.collection_count;
}

} // namespace

// IEEE 37.3.7-37.3.8: a thread ends with its execution, unlike the process
// class object whose scheduler tombstone remains a valid process reference.
// Exported tasks use a distinct scheduler executor to preserve the host C
// stack. VPI exposes the source thread that entered that DPI call chain.
uint64_t vpi::sourceThread(VPIState *state, uint64_t executor) {
  ContextMutexLock lock(state->context);
  auto found = state->threadSources.find(executor);
  return found == state->threadSources.end() ? executor : found->second;
}

namespace {

bool hasThreadLifetime(const __vpiHandle &handle) {
  return handle.form == VPIObjectForm::Thread ||
         (handle.kind == VPIHandleKind::Iterator && handle.hasUse &&
          handle.useForm == VPIObjectForm::Thread);
}

void pruneThreadHandles(VPIState *state) {
  if (!state->hasThreadHandles || state->callDepth || state->callbackDepth)
    return;
  state->hasThreadHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    const auto &handle = *entry->second;
    if (hasThreadLifetime(handle)) {
      if (!threadIsLive(state, handle.logicalProcess)) {
        entry = state->handles.erase(entry);
        continue;
      }
      state->hasThreadHandles = true;
    }
    ++entry;
  }
}

} // namespace

uint64_t vpi::topFrame(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  auto stack = state->frameStacks.find(logicalProcess);
  return stack == state->frameStacks.end() || stack->second.empty()
             ? 0
             : stack->second.back();
}

namespace {

bool frameIsLive(VPIState *state, uint64_t activation) {
  ContextMutexLock lock(state->context);
  auto found = state->frames.find(activation);
  return found != state->frames.end() &&
         (!found->second.logicalProcess ||
          threadIsLive(state, found->second.logicalProcess));
}

void pruneFrameHandles(VPIState *state) {
  if (!state->hasFrameHandles || state->callDepth || state->callbackDepth ||
      state->frameGeneration == state->lastPrunedFrameGeneration)
    return;
  state->hasFrameHandles = false;
  for (auto entry = state->handles.begin(); entry != state->handles.end();) {
    if (entry->second->frameActivation) {
      if (!frameIsLive(state, entry->second->frameActivation)) {
        entry = state->handles.erase(entry);
        continue;
      }
      state->hasFrameHandles = true;
    }
    ++entry;
  }
  state->lastPrunedFrameGeneration = state->frameGeneration;
}

} // namespace

VPICallScope::VPICallScope() : state(currentState()) {
  if (!state && (state = claimWaitingState()))
    acting.emplace(state);
  if (state) {
    state->errorLevel = 0;
    pruneDynamicHandles(state);
    pruneThreadHandles(state);
    pruneFrameHandles(state);
    ++state->callDepth;
  }
}

VPIState *vpi::requireState() {
  VPIState *state = currentState();
  if (!state)
    return nullptr;
  if (state->phase == VPIPhase::StartupRestricted ||
      state->phase == VPIPhase::BeforeEndCompile) {
    setError(state,
             "only callback and system-task registration is allowed during "
             "VPI startup");
    return nullptr;
  }
  return state;
}

__vpiHandle *vpi::findHandle(vpiHandle opaque) {
  VPIState *state = requireState();
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  if (!state || !token) {
    setError(state, "invalid or released VPI handle");
    return nullptr;
  }
  __vpiHandle *handle = state->handles.lookup(token);
  if (!handle || handle->owner != state) {
    setError(state, "invalid or released VPI handle");
    return nullptr;
  }
  if (hasThreadLifetime(*handle) &&
      !threadIsLive(state, handle->logicalProcess)) {
    setError(state, "invalid or finished VPI thread handle");
    return nullptr;
  }
  if (handle->frameActivation && !frameIsLive(state, handle->frameActivation)) {
    setError(state, "invalid or completed VPI frame handle");
    return nullptr;
  }
  if (handle->dynamicObject) {
    ManagedExecutionScope managed(state->context);
    if (managed.getStatus() != TALOS_RT_OK || !managed.getLane() ||
        !dynamicHandleIsLive(*handle, managed.getLane())) {
      setError(state, "invalid or reclaimed VPI class object handle");
      return nullptr;
    }
  }
  return handle;
}

__vpiHandle *vpi::validate(vpiHandle opaque, VPIHandleKind kind) {
  __vpiHandle *handle = findHandle(opaque);
  if (!handle || handle->kind != kind) {
    setError(requireState(), "wrong-kind VPI handle");
    return nullptr;
  }
  return handle;
}

vpiHandle vpi::keepHandle(VPIState *state,
                          std::unique_ptr<__vpiHandle> handle) {
  uintptr_t token = 0;
  if (!talos::runtime::allocateVPIHandleToken(nextHandleToken, token)) {
    setError(state, "VPI handle identifier space is exhausted", vpiSystem);
    return nullptr;
  }
  handle->token = token;
  auto inserted = state->handles.try_emplace(token, std::move(handle));
  if (!inserted.second) {
    setError(state, "VPI handle identifier collision", vpiInternal);
    return nullptr;
  }
  return reinterpret_cast<vpiHandle>(token);
}

vpiHandle vpi::makeThreadHandle(VPIState *state, uint64_t logicalProcess) {
  logicalProcess = sourceThread(state, logicalProcess);
  if (!threadIsLive(state, logicalProcess))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::Thread;
    handle->exactVpiType = vpiThread;
    handle->logicalProcess = logicalProcess;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasThreadHandles = true;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI thread handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle vpi::makeFrameHandle(VPIState *state, uint64_t activation) {
  if (!activation || !frameIsLive(state, activation))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->form = VPIObjectForm::Frame;
    handle->exactVpiType = vpiFrame;
    handle->frameActivation = activation;
    handle->allocationScheme = vpiAutomaticScheme;
    state->hasFrameHandles = true;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI frame handle", vpiSystem);
    return nullptr;
  }
}

// These are scheduler parent identities, not source scopes or activation
// frames. Keep completed ancestors out of the transient thread object graph.
vpiHandle vpi::threadParent(__vpiHandle *source) {
  uint64_t parent = 0;
  auto *context = source->owner->context;
  {
    ContextMutexLock lock(context);
    const uint64_t token = source->logicalProcess;
    if (context->activeLogicalProcessToken == token) {
      parent = context->activeLogicalProcessParent;
    } else if (token & TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG) {
      const uint64_t native = token & ~TALOS_RT_NATIVE_LOGICAL_PROCESS_TAG;
      auto found = context->scheduledProcessIndices.find(native);
      if (found != context->scheduledProcessIndices.end() &&
          found->second < context->scheduledProcesses.size()) {
        const auto &process = context->scheduledProcesses[found->second];
        if (process.token == native && process.instance)
          parent = process.parent;
      }
    } else {
      auto found = context->scheduledDesignTaskIndices.find(token);
      if (found != context->scheduledDesignTaskIndices.end() &&
          found->second < context->scheduledDesignTasks.size()) {
        const auto &task = context->scheduledDesignTasks[found->second];
        if (task.id == token && !task.terminated)
          parent = task.parent;
      }
    }
  }
  return parent ? makeThreadHandle(source->owner, parent) : nullptr;
}

bool vpi::fixedProtectionFor(VPIState *state, talos_rt_design_cursor_v1 cursor,
                             bool &isProtected) {
  isProtected = false;
  VPIFixedPropertyValue property{};
  if (!state)
    return false;
  talos_rt_status status = talos_rt_cached_vpi_fixed_property(
      state->context, cursor, vpiIsProtected, &property);
  if (status == TALOS_RT_EOF) {
    bool protectedStatement = false;
    talos_rt_status statementStatus =
        talos_rt_cached_vpi_statement_is_protected(state->context, cursor,
                                                   &protectedStatement);
    if (statementStatus == TALOS_RT_OK) {
      isProtected = protectedStatement;
      return true;
    }
    if (statementStatus != TALOS_RT_INVALID_HANDLE) {
      setError(state, "VPI statement protection lookup failed", vpiInternal);
      return false;
    }
    return true;
  }
  if (status != TALOS_RT_OK) {
    setError(state, "VPI protection image lookup failed", vpiInternal);
    return false;
  }
  isProtected = property.payload != 0;
  return true;
}

bool vpi::protectedNameIntermediate(VPIState *state, const std::string &name,
                                    size_t stop) {
  auto protectedPrefix = [&](size_t prefixSize) -> std::optional<bool> {
    if (prefixSize == 0 || prefixSize == name.size())
      return std::nullopt;
    talos_rt_design_cursor_v1 intermediate{};
    bool protectedParent = false;
    if (!lookup(state, name.substr(0, prefixSize), intermediate, nullptr,
                &protectedParent))
      return std::nullopt;
    if (!protectedParent) {
      bool isProtected = false;
      if (!fixedProtectionFor(state, intermediate, isProtected))
        return true;
      if (!isProtected)
        return false;
    }
    setError(state, "hierarchical lookup crosses a protected VPI scope",
             vpiError);
    return true;
  };
  std::string_view path(name);
  for (size_t first = 0; first < path.size();) {
    size_t separator = hierarchySeparator(path.substr(first));
    if (separator == std::string_view::npos)
      break;
    separator += first;
    if (separator >= stop)
      break;
    first = separator + 1;
    if (path[separator] == ':') {
      // Prefer the package spelling over a module with the same name.
      if (auto package = protectedPrefix(++first)) {
        if (*package)
          return true;
        continue;
      }
    }
    if (protectedPrefix(separator).value_or(false))
      return true;
  }
  return false;
}

vpiHandle vpi::makeHandle(VPIState *state, talos_rt_design_cursor_v1 cursor,
                          uint32_t exactVpiType, bool statement,
                          bool classDefinitionOrigin,
                          bool inheritedProtection) {
  talos_rt_design_cursor_v1 matchOccurrence{}, subject{};
  auto matched =
      talos_rt_cached_vpi_matched_subject(state->context, cursor, &subject);
  if (matched == TALOS_RT_OK) {
    matchOccurrence = cursor;
    cursor = subject;
  } else if (matched != TALOS_RT_EOF) {
    setError(state, "invalid VPI sequence match subject", vpiInternal);
    return nullptr;
  }
  bool isProtected = false;
  if (!fixedProtectionFor(state, cursor, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->cursor = cursor;
    handle->matchOccurrence = matchOccurrence;
    handle->exactVpiType = exactVpiType;
    handle->statement = statement;
    handle->protectedObject = isProtected || inheritedProtection;
    handle->classDefinitionOrigin = classDefinitionOrigin;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI handle", vpiInternal);
    return nullptr;
  }
}

// Bind an immutable member declaration to a receiver only when the member
// needs an instance. Static members retain their independent lifetime.
vpiHandle vpi::makeRelatedHandle(__vpiHandle *source,
                                 talos_rt_design_cursor_v1 target,
                                 uint32_t targetType, bool statement) {
  uint32_t sourceType = source->exactVpiType;
  if (!sourceType)
    (void)talos_rt_cached_vpi_type(source->owner->context, source->cursor,
                                   &sourceType);
  vpiHandle result =
      makeHandle(source->owner, target, targetType, statement,
                 talos::runtime::hasClassDefinitionValueOrigin(
                     sourceType, source->classDefinitionOrigin, targetType));
  if (auto *handle = findHandle(result))
    inheritExpressionContext(*handle, *source);
  // IEEE 1800-2023 37.17: the select s.k written in an expression is the member
  // variable k of s, the object that vpiMember of s and a lookup by name give.
  VPIExpressionInfo expression{};
  if (result && !statement &&
      talos_rt_cached_vpi_expression(source->owner->context, target,
                                     &expression) == TALOS_RT_OK &&
      talos::reflection::isVPIExpressionMember(expression.kind,
                                               expression.code)) {
    __vpiHandle aggregate;
    aggregate.owner = source->owner;
    if (talos_rt_cached_vpi_expression_operand(
            source->owner->context, target, 0, &aggregate.cursor,
            &aggregate.exactVpiType) == TALOS_RT_OK) {
      inheritExpressionContext(aggregate, *source);
      if (vpiHandle variable =
              handleByAggregateMember(&aggregate, expression.code - 1)) {
        source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
        return variable;
      }
    }
  }
  if (!result || !source->dynamicObject)
    return result;
  VPIClassMemberBinding member{};
  talos_rt_status status =
      talos_rt_cached_vpi_class_member(source->owner->context, target, &member);
  bool instanceMember = status == TALOS_RT_OK && !member.isStatic;
  if (status != TALOS_RT_OK && status != TALOS_RT_EOF) {
    source->owner->handles.erase(reinterpret_cast<uintptr_t>(result));
    setError(source->owner, "VPI class member binding is invalid", vpiInternal);
    return nullptr;
  }
  if (instanceMember || targetType == vpiConstraint ||
      targetType == vpiAttribute ||
      (sourceType == vpiAttribute && targetType == vpiOperation)) {
    auto *handle = findHandle(result);
    if (!handle)
      return nullptr;
    handle->dynamicObject = source->dynamicObject;
    handle->dynamicIdentity = source->dynamicIdentity;
    handle->frameActivation = source->frameActivation;
    handle->localDeclarationID = source->localDeclarationID;
    handle->allocationScheme = vpiDynamicScheme;
  }
  return result;
}

vpiHandle vpi::makeTypespecHandle(VPIState *state,
                                  talos_rt_design_cursor_v1 base,
                                  talos_rt_design_cursor_v1 semanticCursor,
                                  bool honorAlias, bool suppressDimension,
                                  bool originalDefault) {
  talos_rt_design_semantic_type_info_v1 info{};
  if (!state || talos_rt_cached_design_semantic_type_info(
                    state->context, semanticCursor, &info) != TALOS_RT_OK)
    return nullptr;
  if (suppressDimension) {
    projectScalarBitTypespec(info);
    honorAlias = false;
  }
  if (honorAlias && info.alias_object.offset != 0) {
    uint32_t exactType = 0;
    if (talos_rt_cached_vpi_type(state->context, info.alias_object,
                                 &exactType) != TALOS_RT_OK)
      return nullptr;
    return makeHandle(state, info.alias_object, exactType);
  }
  uint32_t baseType = 0;
  const bool enumConstant =
      info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM &&
      info.identity_target.offset != 0 &&
      talos_rt_cached_vpi_type(state->context, base, &baseType) ==
          TALOS_RT_OK &&
      baseType == vpiConstant;
  if ((info.kind == TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE ||
       enumConstant) &&
      info.identity_target.offset != 0) {
    uint32_t expectedType = info.kind == TALOS_RT_DESIGN_SEMANTIC_ENUM
                                ? vpiEnumTypespec
                                : vpiInterfaceTypespec;
    uint32_t exactType = 0;
    if (talos_rt_cached_vpi_type(state->context, info.identity_target,
                                 &exactType) != TALOS_RT_OK ||
        exactType != expectedType)
      return nullptr;
    return makeHandle(state, info.identity_target, exactType);
  }
  if (info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE ||
      info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
    talos_rt_design_cursor_v1 canonical{};
    auto status = talos_rt_cached_vpi_semantic_class_typespec(
        state->context, semanticCursor, &canonical);
    if (status == TALOS_RT_OK)
      return makeHandle(state, canonical, vpiClassTypespec);
    if (status != TALOS_RT_EOF)
      return nullptr;
  }
  uint32_t exactType = info.public_vpi_kind;
  if (exactType == 0)
    return nullptr;
  bool isProtected = false;
  if (!fixedProtectionFor(state, base, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->form = VPIObjectForm::Typespec;
    handle->cursor = base;
    handle->semanticCursor = semanticCursor;
    handle->exactVpiType = exactType;
    handle->protectedObject = isProtected;
    handle->suppressSemanticAlias = !honorAlias;
    handle->suppressSemanticDimension = suppressDimension;
    handle->originalTypeDefault = originalDefault;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI typespec handle", vpiSystem);
    return nullptr;
  }
}

vpiHandle vpi::makeSemanticObjectHandle(
    VPIState *state, VPIObjectForm form, talos_rt_design_cursor_v1 base,
    talos_rt_design_cursor_v1 semanticCursor, uint32_t semanticEdge,
    uint32_t exactType, int64_t integralValue) {
  bool isProtected = false;
  if (!fixedProtectionFor(state, base, isProtected))
    return nullptr;
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Object;
    handle->form = form;
    handle->cursor = base;
    handle->semanticCursor = semanticCursor;
    handle->semanticEdge = semanticEdge;
    handle->exactVpiType = exactType;
    handle->integralValue = integralValue;
    handle->protectedObject = isProtected;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate derived VPI handle", vpiSystem);
    return nullptr;
  }
}

namespace {

vpiHandle allocateCallbackHandle(VPIState *state, uint64_t callbackId) {
  TALOS_RT_TRY {
    auto node = state->handles.takeCallbackNode();
    if (node) {
      uintptr_t token = 0;
      if (!talos::runtime::allocateVPIHandleToken(nextHandleToken, token)) {
        setError(state, "VPI handle identifier space is exhausted", vpiSystem);
        return nullptr;
      }
      node.key() = token;
      node.mapped()->token = token;
      node.mapped()->form = VPIObjectForm::Design;
      node.mapped()->cursor.offset = callbackId;
      if (!state->handles.insertCallbackNode(std::move(node))) {
        setError(state, "VPI handle identifier collision", vpiInternal);
        return nullptr;
      }
      return reinterpret_cast<vpiHandle>(token);
    }
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::Callback;
    handle->cursor.offset = callbackId;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI callback handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI callback handle", vpiInternal);
    return nullptr;
  }
}

} // namespace

vpiHandle vpi::makeCallbackHandle(VPIState *state, uint64_t id, bool alias) {
  auto &callback = state->callbacks.at(id);
  vpiHandle handle = allocateCallbackHandle(state, id);
  if (!handle)
    return nullptr;
  const auto token = reinterpret_cast<uintptr_t>(handle);
  if (alias) {
    TALOS_RT_TRY { callback.aliasTokens.push_back(token); }
    TALOS_RT_CATCH_ALL {
      state->handles.recycleCallback(token);
      setError(state, "could not retain callback iterator alias", vpiSystem);
      return nullptr;
    }
  } else
    callback.primaryToken = token;
  return handle;
}

vpiHandle vpi::makeValueChangeCallbackHandle(VPIState *state,
                                             uint64_t callbackId, bool alias) {
  auto result = allocateCallbackHandle(state, callbackId);
  if (!result)
    return nullptr;
  const uintptr_t token = reinterpret_cast<uintptr_t>(result);
  state->handles.lookup(token)->form = VPIObjectForm::ValueChangeCallback;
  if (alias) {
    TALOS_RT_TRY {
      state->valueChanges.find(callbackId)->aliasTokens.push_back(token);
    }
    TALOS_RT_CATCH_ALL {
      state->handles.recycleCallback(token);
      setError(state, "could not retain callback iterator alias", vpiSystem);
      return nullptr;
    }
  }
  return result;
}

vpiHandle vpi::makeSystemTfHandle(VPIState *state, uint64_t systemTfId) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::SystemTf;
    handle->cursor.offset = systemTfId;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI system task/function handle arena is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI system task/function handle",
             vpiInternal);
    return nullptr;
  }
}

vpiHandle vpi::makeInterModPathHandle(
    VPIState *state, const std::vector<VPIInterModPathEndpoint> &endpoints) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::InterModPath;
    handle->interModPathEndpoints = endpoints;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI intermodule-path handle arena is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI intermodule-path handle",
             vpiInternal);
    return nullptr;
  }
}

vpiHandle vpi::makeTimeQueueHandle(VPIState *state, uint64_t scheduledTime) {
  TALOS_RT_TRY {
    auto handle = std::make_unique<__vpiHandle>();
    handle->owner = state;
    handle->kind = VPIHandleKind::TimeQueue;
    handle->cursor.offset = scheduledTime;
    return keepHandle(state, std::move(handle));
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI time-queue handle arena is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not allocate VPI time-queue handle", vpiInternal);
    return nullptr;
  }
}

bool vpi::lookup(VPIState *state, const std::string &name,
                 talos_rt_design_cursor_v1 &cursor, size_t *statementStart,
                 bool *protectedParent) {
  if (statementStart)
    *statementStart = std::string_view::npos;
  if (protectedParent)
    *protectedParent = false;
  if (designLookupByName(state, name, cursor))
    return true;
  if (talos::reflection::isVPICompilationUnitName(name))
    return false;
  std::string_view path(name);
  talos_rt_design_cursor_v1 owner{};
  size_t suffix = 0;
  // Find the indexed lexical ancestor. Subsequent names are resolved from its
  // internal scope inventory, with no additional name-index rows.
  for (size_t first = 0; first < path.size();) {
    size_t separator = hierarchySeparator(path.substr(first));
    if (separator == std::string_view::npos)
      break;
    separator += first;
    bool namespaceSeparator = path[separator] == ':';
    first = separator + (namespaceSeparator ? 2 : 1);
    talos_rt_design_cursor_v1 candidate{};
    if (!(namespaceSeparator &&
          designLookupByName(state, path.substr(0, first), candidate))) {
      if (!designLookupByName(state, path.substr(0, separator), candidate))
        break;
      if (namespaceSeparator) {
        uint32_t type = 0;
        if (talos_rt_cached_vpi_type(state->context, candidate, &type) !=
                TALOS_RT_OK ||
            (type != vpiPackage && type != vpiClassDefn &&
             type != vpiClassTypespec))
          return false;
      }
    }
    owner = candidate;
    suffix = first;
  }
  if (!owner.offset)
    return false;
  auto match = lookupStatementPath(state, owner, false, path.substr(suffix));
  if (!match)
    return false;
  cursor = match->cursor;
  if (statementStart)
    *statementStart = suffix;
  if (protectedParent)
    *protectedParent = match->protectedParent;
  return true;
}

void vpi::inheritExpressionContext(__vpiHandle &target,
                                   const __vpiHandle &source) {
  const uint64_t activation = source.expressionFrameActivation
                                  ? source.expressionFrameActivation
                                  : source.frameActivation;
  if (!activation)
    return;
  if (target.exactVpiType == vpiAttribute) {
    target.expressionFrameActivation = activation;
    return;
  }
  talos_rt_design_info_v1 info{};
  const bool local =
      talos_rt_cached_design_info(target.owner->context, target.cursor,
                                  &info) == TALOS_RT_OK &&
      (info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL);
  VPIExpressionInfo expression{};
  if (!local && !target.statement &&
      talos_rt_cached_vpi_expression(target.owner->context, target.cursor,
                                     &expression) != TALOS_RT_OK)
    return;
  target.expressionFrameActivation = activation;
  if (!local)
    return;
  auto *state = target.owner;
  auto frame = state->frames.find(activation);
  std::vector<VPIFrameLocalBinding> locals;
  while (frame != state->frames.end()) {
    const auto &scope = frame->second;
    auto status = talos_rt_cached_vpi_frame_locals(
        state->context, scope.lexicalCodeUnit, scope.lexicalScope, locals);
    if (status != TALOS_RT_OK)
      return;
    for (const auto &binding : locals) {
      if (binding.declaration.offset != target.cursor.offset)
        continue;
      target.frameActivation = scope.id;
      target.localDeclarationID = binding.id;
      target.allocationScheme = vpiAutomaticScheme;
      state->hasFrameHandles = true;
      return;
    }
    // Stop at this invocation's code-unit scope, including recursive calls.
    // Caller activations cannot supply an unbound callee declaration.
    auto owner = state->frameLexicalOwners.find(scope.codeUnit);
    if (owner == state->frameLexicalOwners.end() ||
        scope.lexicalScope.offset == owner->second.second.offset)
      return;
    frame = state->frames.find(scope.parent);
  }
}

extern "C" TALOS_VPI_EXPORT void vpi_get_time(vpiHandle opaque,
                                              p_vpi_time destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI time destination is null");
    return;
  }

  int32_t unit = 0;
  int32_t precision = 0;
  if (!globalTimeExponent(state, precision))
    return;
  unit = precision;
  uint64_t ticks = state->context->schedulerTime;
  if (opaque) {
    __vpiHandle *handle = findHandle(opaque);
    if (!handle)
      return;
    if (handle->kind == VPIHandleKind::TimeQueue) {
      ticks = handle->cursor.offset;
    } else if (handle->kind == VPIHandleKind::Object) {
      if (!allowProtectedSource(handle, "vpi_get_time"))
        return;
      auto scope = timeScopeFor(handle);
      if (!scope) {
        setError(state, "VPI object timescale metadata is unavailable",
                 vpiNotice);
        return;
      }
      unit = scope->timeUnit;
    } else {
      setError(state, "VPI handle does not have simulation time", vpiNotice);
      return;
    }
  }

  switch (destination->type) {
  case vpiSimTime:
    destination->high = static_cast<PLI_UINT32>(ticks >> 32);
    destination->low = static_cast<PLI_UINT32>(ticks);
    destination->real = 0.0;
    return;
  case vpiScaledRealTime:
    destination->high = 0;
    destination->low = 0;
    destination->real = static_cast<double>(
        static_cast<long double>(ticks) *
        std::pow(10.0L, static_cast<long double>(precision - unit)));
    return;
  case vpiSuppressTime:
    destination->high = 0;
    destination->low = 0;
    destination->real = 0.0;
    return;
  default:
    setError(state, "unsupported VPI time format");
    return;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_release_handle(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  if (!state || !token) {
    setError(state, "VPI handle was already released or is invalid");
    return 0;
  }
  auto found = state->handles.find(token);
  if (found == state->handles.end() || found->second->owner != state) {
    setError(state, "VPI handle was already released or is invalid");
    return 0;
  }
  if ((found->second->dynamicObject || hasThreadLifetime(*found->second)) &&
      !findHandle(opaque))
    return 0;
  if (found->second->kind == VPIHandleKind::Callback) {
    bool live = true;
    if (found->second->form == VPIObjectForm::ValueChangeCallback) {
      auto *record = state->valueChanges.find(found->second->cursor.offset);
      live = record != nullptr;
      if (record) {
        auto &aliases = record->aliasTokens;
        aliases.erase(std::remove(aliases.begin(), aliases.end(), token),
                      aliases.end());
      }
    } else if (auto record =
                   state->callbacks.find(found->second->cursor.offset);
               record != state->callbacks.end()) {
      if (record->second.primaryToken == token)
        record->second.primaryToken = 0;
      else {
        auto &aliases = record->second.aliasTokens;
        aliases.erase(std::remove(aliases.begin(), aliases.end(), token),
                      aliases.end());
      }
    }
    state->handles.recycleCallback(token);
    if (!live) {
      setError(state, "VPI callback registration no longer exists");
      return 0;
    }
  } else
    state->handles.erase(found);
  return 1;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_free_object(vpiHandle object) {
  return vpi_release_handle(object);
}

extern "C" TALOS_VPI_EXPORT PLI_INT32
vpi_chk_error(p_vpi_error_info destination) {
  VPIState *state = currentState();
  std::optional<ActingThread> acting;
  if (!state && (state = claimWaitingState()))
    acting.emplace(state);
  if (!state || state->errorLevel == 0)
    return 0;
  int level = state->errorLevel;
  if (destination) {
    *destination = {};
    destination->state =
        state->phase == VPIPhase::CompilingSystemTasks ? vpiCompile : vpiRun;
    destination->level = level;
    destination->message = state->errorMessage.data();
    destination->product = const_cast<char *>("talos");
    destination->code = state->errorCode.data();
  }
  return level;
}
