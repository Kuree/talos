//===- VPILifecycle.cpp - Startup, user tasks and run-time entry points ---===//
//
// talos_rt frame/export ABI, startup, user system tasks, run-time entry
// points, vpi_control, coverage, MCD/printf, vlog_info.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "VPIHandleToken.h"
#include "talos/Version.h"

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <new>
#include <system_error>

using namespace talos::runtime::vpi;

extern "C" TALOS_VPI_EXPORT const talos_rt_vpi_object_model_v1 *
talos_rt_v1_vpi_object_model(void) {
  static const talos_rt_vpi_object_model_v1 model{
      talos::reflection::vpiObjectModelImage,
      sizeof(talos::reflection::vpiObjectModelImage),
      talos::reflection::vpiObjectModelImageFingerprint};
  return &model;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_enter(
    talos_rt_context *context, uint64_t codeUnitID, uint32_t originKind,
    uint64_t originID, uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!context || !outActivation || originKind > TALOS_RT_VPI_FRAME_DPI_EXPORT)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  talos_rt_design_cursor_v1 scope{}, origin{};
  bool originIsStatement = false;
  uint64_t lexicalCodeUnit = UINT64_MAX;
  talos_rt_status status = TALOS_RT_OK;
  TALOS_RT_TRY {
    auto owner = state->frameLexicalOwners.find(codeUnitID);
    if (owner != state->frameLexicalOwners.end()) {
      lexicalCodeUnit = owner->second.first;
      scope = owner->second.second;
    } else {
      status = talos_rt_cached_vpi_code_unit_scope(context, codeUnitID, &scope,
                                                   &lexicalCodeUnit);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
      state->frameLexicalOwners.emplace(codeUnitID,
                                        std::make_pair(lexicalCodeUnit, scope));
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
  status = talos_rt_cached_vpi_frame_origin(context, originKind, originID,
                                            &origin, &originIsStatement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  const uint64_t parent = topFrame(state, process);
  if (originKind == TALOS_RT_VPI_FRAME_CODE_UNIT_SCOPE) {
    if (parent || originID != codeUnitID)
      return TALOS_RT_INVALID_FRAME;
  } else if (originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (originID != codeUnitID || state->exports.empty())
      return TALOS_RT_INVALID_FRAME;
    const auto &dispatch = state->exports.back();
    if (dispatch.codeUnit != codeUnitID || dispatch.process != process ||
        !dispatch.ticket)
      return TALOS_RT_INVALID_FRAME;
    auto calls = state->frameCalls.find(process);
    if (calls == state->frameCalls.end() || calls->second.empty())
      return TALOS_RT_INVALID_FRAME;
    const auto &call = calls->second.back();
    if (call.ticket != dispatch.ticket ||
        call.phase != VPIFrameCallPhase::Prepared || call.parent != parent)
      return TALOS_RT_INVALID_FRAME;
  } else if (originKind == TALOS_RT_VPI_FRAME_NET_RESOLUTION) {
    status =
        talos_rt_cached_vpi_resolution_target(context, originID, codeUnitID);
    if (status != TALOS_RT_OK)
      return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  } else {
    uint64_t owner = UINT64_MAX;
    talos_rt_design_cursor_v1 checked{};
    bool callIsStatement = false;
    status = originKind == TALOS_RT_VPI_FRAME_CALL
                 ? talos_rt_cached_vpi_call(context, originID, &checked, &owner,
                                            &callIsStatement)
                 : talos_rt_cached_vpi_statement(context, originID, &checked,
                                                 &owner);
    if (status != TALOS_RT_OK)
      return status;
    talos_rt_design_cursor_v1 initialized{};
    const bool initializer = originKind == TALOS_RT_VPI_FRAME_CALL &&
                             talos_rt_cached_vpi_initializer(
                                 context, owner, &initialized) == TALOS_RT_OK;
    if ((!initializer &&
         (!parent || owner != state->frames.at(parent).lexicalCodeUnit)) ||
        (originKind == TALOS_RT_VPI_FRAME_STATEMENT_SCOPE &&
         (owner != lexicalCodeUnit ||
          codeUnitID != state->frames.at(parent).codeUnit)))
      return TALOS_RT_INVALID_FRAME;
    if (originKind == TALOS_RT_VPI_FRAME_CALL) {
      status = talos_rt_cached_vpi_call_target(context, originID, codeUnitID);
      if (status != TALOS_RT_OK)
        return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
    }
  }
  if (!state->nextFrameActivation)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    const uint64_t id = state->nextFrameActivation;
    auto [stack, createdStack] = state->frameStacks.try_emplace(process);
    struct Rollback {
      VPIState *state;
      uint64_t process;
      uint64_t id;
      bool createdStack;
      bool insertedFrame = false;
      bool committed = false;
      ~Rollback() {
        if (committed)
          return;
        if (insertedFrame)
          state->frames.erase(id);
        if (createdStack)
          state->frameStacks.erase(process);
      }
    } rollback{state, process, id, createdStack};
    rollback.insertedFrame =
        state->frames
            .emplace(id,
                     VPIFrameActivation{
                         id,
                         parent,
                         process,
                         codeUnitID,
                         lexicalCodeUnit,
                         origin,
                         {},
                         originIsStatement,
                         originKind == TALOS_RT_VPI_FRAME_STATEMENT_SCOPE
                             ? origin
                             : scope,
                         {}})
            .second;
    if (!rollback.insertedFrame)
      return TALOS_RT_OUT_OF_RESOURCES;
    stack->second.push_back(id);
    rollback.committed = true;
    ++state->nextFrameActivation;
    *outActivation = id;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

static talos_rt_status prepareVPIFrameCall(VPIState *state, uint64_t process,
                                           uint64_t parent, uint32_t originKind,
                                           uint64_t originID,
                                           uint64_t *outTicket) {
  if (!state->nextCallTicket)
    return TALOS_RT_OUT_OF_RESOURCES;
  TALOS_RT_TRY {
    auto [calls, inserted] = state->frameCalls.try_emplace(process);
    auto &records = calls->second;
    while (!records.empty() &&
           records.back().phase == VPIFrameCallPhase::Cancelled)
      records.pop_back();
    if (!records.empty() && records.back().phase != VPIFrameCallPhase::Entered)
      return TALOS_RT_INVALID_LIFECYCLE;
    struct Rollback {
      VPIState *state;
      uint64_t process;
      bool inserted;
      bool committed = false;
      ~Rollback() {
        if (inserted && !committed)
          state->frameCalls.erase(process);
      }
    } rollback{state, process, inserted};
    uint64_t ticket = state->nextCallTicket;
    records.push_back(
        {ticket, originID, parent, originKind, 0, VPIFrameCallPhase::Prepared});
    ++state->nextCallTicket;
    *outTicket = ticket;
    rollback.committed = true;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

// A pending call is an explicit source occurrence, separate from its eventual
// activation. In particular, preparing a task call must not increase the frame
// depth that the scheduler saves for its caller.
extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_call_prepare(
    talos_rt_context *context, uint64_t callID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !callID || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  uint64_t parent = topFrame(state, process);
  talos_rt_design_cursor_v1 source{};
  uint64_t owner = 0;
  bool statement = false;
  auto status =
      talos_rt_cached_vpi_call(context, callID, &source, &owner, &statement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  talos_rt_design_cursor_v1 initialized{};
  const bool initializer = talos_rt_cached_vpi_initializer(
                               context, owner, &initialized) == TALOS_RT_OK;
  if (!initializer &&
      (!parent || owner != state->frames.at(parent).lexicalCodeUnit))
    return TALOS_RT_INVALID_FRAME;
  status = talos_rt_cached_vpi_frame_origin(context, TALOS_RT_VPI_FRAME_CALL,
                                            callID, &source, &statement);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  return prepareVPIFrameCall(state, process, parent, TALOS_RT_VPI_FRAME_CALL,
                             callID, outTicket);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_resolution_prepare(
    talos_rt_context *context, uint64_t netID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  talos_rt_design_cursor_v1 net{}, function{};
  auto status =
      talos_rt_cached_vpi_net_resolution(context, netID, &net, &function);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  return prepareVPIFrameCall(state, process, topFrame(state, process),
                             TALOS_RT_VPI_FRAME_NET_RESOLUTION, netID,
                             outTicket);
}

talos_rt_status
talos_rt_vpi_export_begin(talos_rt_context *context,
                          const talos_rt_export_descriptor_v1 *descriptor,
                          uint64_t *outToken) {
  if (outToken)
    *outToken = 0;
  if (!context || !descriptor || !outToken)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  if (!state->nextExportToken)
    return TALOS_RT_OUT_OF_RESOURCES;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  uint64_t depth = 0;
  auto stack = state->frameStacks.find(process);
  if (stack != state->frameStacks.end())
    depth = stack->second.size();
  TALOS_RT_TRY {
    state->exports.push_back({state->nextExportToken, descriptor->code_unit_id,
                              descriptor->scope_id, process, depth,
                              context->activeLogicalProcessToken,
                              bool(descriptor->flags & TALOS_RT_EXPORT_TASK),
                              state->callDepth, state->callbackDepth});
    *outToken = state->nextExportToken++;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

talos_rt_status talos_rt_vpi_export_task_enter(talos_rt_context *context,
                                               uint64_t executor) {
  if (!context || !executor)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state->exports.empty() || !state->exports.back().ticket)
    return TALOS_RT_OK;
  auto &dispatch = state->exports.back();
  if (!dispatch.isTask || dispatch.executor || !dispatch.process ||
      dispatch.hostExecutor != context->activeLogicalProcessToken ||
      executor == dispatch.process || state->threadSources.count(executor))
    return TALOS_RT_INVALID_LIFECYCLE;
  auto calls = state->frameCalls.find(dispatch.process);
  if (calls == state->frameCalls.end() || calls->second.empty() ||
      calls->second.back().ticket != dispatch.ticket ||
      calls->second.back().phase != VPIFrameCallPhase::Prepared)
    return TALOS_RT_INVALID_FRAME;
  uint64_t unit = 0;
  auto status = talos_rt_logical_process_origin(context, executor, &unit);
  if (status != TALOS_RT_OK || unit != dispatch.codeUnit)
    return status == TALOS_RT_OK ? TALOS_RT_INVALID_ARGUMENT : status;
  TALOS_RT_TRY {
    state->exportExecutors.emplace(
        executor, VPIExportExecutor{dispatch.process, dispatch.frameDepth,
                                    dispatch.token});
    TALOS_RT_TRY { state->threadSources.emplace(executor, dispatch.process); }
    TALOS_RT_CATCH_ALL {
      state->exportExecutors.erase(executor);
      TALOS_RT_RETHROW;
    }
    dispatch.executor = executor;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

talos_rt_status talos_rt_vpi_export_end(talos_rt_context *context,
                                        uint64_t token) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return token ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  if (!token || state->exports.empty() || state->exports.back().token != token)
    return TALOS_RT_INVALID_FRAME;
  auto dispatch = state->exports.back();
  state->exports.pop_back();
  if (dispatch.executor)
    state->exportExecutors.erase(dispatch.executor);
  // Uninstrumented exports leave no frame state. An instrumented bridge that
  // exits exceptionally must not strand a callee or an unconsumed ticket.
  if (!dispatch.ticket)
    return TALOS_RT_OK;
  auto stack = state->frameStacks.find(dispatch.process);
  uint64_t depth = stack == state->frameStacks.end() ? 0 : stack->second.size();
  if (depth < dispatch.frameDepth)
    return TALOS_RT_OK; // A nonlocal disable already unwound the caller.
  auto status = talos_rt_vpi_frame_unwind_process(context, dispatch.process,
                                                  dispatch.frameDepth);
  if (status != TALOS_RT_OK)
    return status;
  auto calls = state->frameCalls.find(dispatch.process);
  if (calls != state->frameCalls.end()) {
    auto &records = calls->second;
    auto first =
        std::find_if(records.begin(), records.end(), [&](const auto &call) {
          return call.ticket == dispatch.ticket;
        });
    records.erase(first, records.end());
    if (records.empty())
      state->frameCalls.erase(calls);
  }
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_export_prepare(
    talos_rt_context *context, uint64_t codeUnitID, uint64_t *outTicket) {
  if (outTicket)
    *outTicket = 0;
  if (!context || !outTicket)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  if (state->exports.empty())
    return TALOS_RT_INVALID_LIFECYCLE;
  auto &dispatch = state->exports.back();
  if (dispatch.codeUnit != codeUnitID)
    return TALOS_RT_INVALID_ARGUMENT;
  if (dispatch.hostExecutor != context->activeLogicalProcessToken ||
      dispatch.ticket)
    return TALOS_RT_INVALID_LIFECYCLE;
  auto status = talos_rt_cached_vpi_export_target(
      context, codeUnitID, dispatch.scope, dispatch.isTask);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  status = prepareVPIFrameCall(
      state, dispatch.process, topFrame(state, dispatch.process),
      TALOS_RT_VPI_FRAME_DPI_EXPORT, codeUnitID, outTicket);
  if (status == TALOS_RT_OK)
    dispatch.ticket = *outTicket;
  return status;
}

talos_rt_status talos_rt_vpi_pending_call(talos_rt_context *context,
                                          uint64_t *outCallID) {
  if (outCallID)
    *outCallID = 0;
  if (!context || !outCallID)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (calls == state->frameCalls.end() || calls->second.empty() ||
      calls->second.back().phase != VPIFrameCallPhase::Prepared)
    return TALOS_RT_OK;
  if (topFrame(state, process) != calls->second.back().parent)
    return TALOS_RT_INVALID_FRAME;
  if (calls->second.back().originKind == TALOS_RT_VPI_FRAME_CALL)
    *outCallID = calls->second.back().originID;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_enter_prepared(talos_rt_context *context,
                                     uint64_t codeUnitID, uint32_t isTask,
                                     uint64_t *outActivation) {
  if (outActivation)
    *outActivation = 0;
  if (!context || !codeUnitID || isTask > 1 || !outActivation)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (calls == state->frameCalls.end() || calls->second.empty())
    return TALOS_RT_INVALID_FRAME;
  auto &call = calls->second.back();
  if (call.phase != VPIFrameCallPhase::Prepared ||
      topFrame(state, process) != call.parent)
    return TALOS_RT_INVALID_LIFECYCLE;
  // Check the source target before the execution transport. A function that
  // cannot implement this invocation is a bad target even if its ABI mode also
  // differs from the requested handoff.
  talos_rt_status targetStatus;
  if (call.originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (state->exports.empty() || state->exports.back().ticket != call.ticket ||
        state->exports.back().process != process)
      return TALOS_RT_INVALID_FRAME;
    const auto &dispatch = state->exports.back();
    targetStatus =
        codeUnitID == call.originID
            ? talos_rt_cached_vpi_export_target(context, codeUnitID,
                                                dispatch.scope, dispatch.isTask)
            : TALOS_RT_EOF;
  } else {
    targetStatus = call.originKind == TALOS_RT_VPI_FRAME_CALL
                       ? talos_rt_cached_vpi_call_target(context, call.originID,
                                                         codeUnitID)
                       : talos_rt_cached_vpi_resolution_target(
                             context, call.originID, codeUnitID);
  }
  if (targetStatus != TALOS_RT_OK)
    return targetStatus == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT
                                        : targetStatus;
  bool physicalTask = false;
  auto transport = talos_rt_cached_vpi_code_unit_transport(context, codeUnitID,
                                                           &physicalTask);
  if (transport != TALOS_RT_OK)
    return transport == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : transport;
  if (physicalTask != bool(isTask))
    return TALOS_RT_INVALID_LIFECYCLE;
  if (isTask && call.originKind == TALOS_RT_VPI_FRAME_DPI_EXPORT) {
    if (state->exports.back().executor != context->activeLogicalProcessToken)
      return TALOS_RT_INVALID_FRAME;
  } else if (isTask) {
    uint64_t actualCall = 0;
    auto status = talos_rt_vpi_activation_callsite(context, &actualCall);
    if (status != TALOS_RT_OK)
      return status;
    if (actualCall != call.originID)
      return TALOS_RT_INVALID_FRAME;
  }
  auto status = talos_rt_v1_vpi_frame_enter(
      context, codeUnitID, call.originKind, call.originID, outActivation);
  if (status != TALOS_RT_OK)
    return status;
  call.callee = *outActivation;
  call.phase = VPIFrameCallPhase::Entered;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_call_finish(talos_rt_context *context, uint64_t ticket) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return ticket ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  uint64_t process = sourceThread(state, context->activeLogicalProcessToken);
  auto calls = state->frameCalls.find(process);
  if (!ticket || calls == state->frameCalls.end())
    return TALOS_RT_INVALID_FRAME;
  auto &records = calls->second;
  // Disabling an enclosing scope can bypass inner call continuations. Their
  // cancelled tickets cannot become the source of a later callee activation.
  while (!records.empty() && records.back().ticket != ticket &&
         records.back().phase == VPIFrameCallPhase::Cancelled)
    records.pop_back();
  if (records.empty() || records.back().ticket != ticket)
    return TALOS_RT_INVALID_FRAME;
  const auto &call = records.back();
  if (call.phase != VPIFrameCallPhase::Cancelled &&
      (call.phase != VPIFrameCallPhase::Completed ||
       topFrame(state, process) != call.parent))
    return TALOS_RT_INVALID_LIFECYCLE;
  records.pop_back();
  if (records.empty())
    state->frameCalls.erase(calls);
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_bind(
    talos_rt_context *context, uint64_t localID, uint64_t automaticReference) {
  if (!context || !localID || !automaticReference)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  const uint64_t activation =
      topFrame(state, context->activeLogicalProcessToken);
  auto frame = state->frames.find(activation);
  if (frame == state->frames.end())
    return TALOS_RT_INVALID_FRAME;
  VPIFrameLocalBinding local;
  auto status = talos_rt_cached_vpi_frame_local(context, localID, &local);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (local.lexicalCodeUnitID != frame->second.lexicalCodeUnit ||
      local.scope.offset != frame->second.lexicalScope.offset)
    return TALOS_RT_INVALID_FRAME;
  talos_rt_design_info_v1 info{};
  status = talos_rt_cached_design_info(context, local.declaration, &info);
  if (status != TALOS_RT_OK)
    return status;
  status = talos_rt_vpi_automatic_validate(context, automaticReference,
                                           info.bit_width);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY {
    auto [entry, inserted] = frame->second.localReferences.emplace(
        localID, VPIFrameReference{0, automaticReference});
    return inserted || entry->second == VPIFrameReference{0, automaticReference}
               ? TALOS_RT_OK
               : TALOS_RT_INVALID_FRAME;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_bind_alias(
    talos_rt_context *context, uint64_t localID, talos_rt_object_v1 *owner,
    uint64_t payload, uint32_t managed) {
  if (!context || !localID || managed > 2 || (!managed && owner) ||
      (managed && !owner) || (managed == 2 && payload))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  auto frame =
      state->frames.find(topFrame(state, context->activeLogicalProcessToken));
  if (frame == state->frames.end())
    return TALOS_RT_INVALID_FRAME;
  VPIFrameLocalBinding local;
  auto status = talos_rt_cached_vpi_frame_local(context, localID, &local);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (local.lexicalCodeUnitID != frame->second.lexicalCodeUnit ||
      local.scope.offset != frame->second.lexicalScope.offset)
    return TALOS_RT_INVALID_FRAME;
  talos_rt_design_info_v1 info{};
  status = talos_rt_cached_design_info(context, local.declaration, &info);
  if (status != TALOS_RT_OK)
    return status;
  TALOS_RT_TRY {
    ManagedExecutionScope execution(context);
    if (execution.getStatus() != TALOS_RT_OK)
      return execution.getStatus();
    if (managed && !talos_rt_managed_object_belongs_to(context, owner))
      return TALOS_RT_INVALID_HANDLE;
    VPIFrameReference reference{managed + 1, payload, owner,
                                managed ? talos_rt_v1_object_id(owner) : 0};
    status = readFrameReference(state, reference, local.declaration, info, 0,
                                info.bit_width, nullptr, nullptr);
    if (status != TALOS_RT_OK)
      return status;
    auto [entry, inserted] =
        frame->second.localReferences.emplace(localID, reference);
    return inserted || entry->second == reference ? TALOS_RT_OK
                                                  : TALOS_RT_INVALID_FRAME;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_RESOURCES; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status talos_rt_v1_vpi_frame_checkpoint(
    talos_rt_context *context, uint64_t statementID) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  const uint64_t id = topFrame(state, context->activeLogicalProcessToken);
  if (!id)
    return TALOS_RT_INVALID_FRAME;
  auto &frame = state->frames.at(id);
  if (!statementID) {
    frame.statement = {};
    frame.statementUnavailable = true;
    return TALOS_RT_OK;
  }
  talos_rt_design_cursor_v1 statement{};
  uint64_t owner = UINT64_MAX;
  const auto status =
      talos_rt_cached_vpi_statement(context, statementID, &statement, &owner);
  if (status != TALOS_RT_OK)
    return status == TALOS_RT_EOF ? TALOS_RT_INVALID_ARGUMENT : status;
  if (owner != frame.lexicalCodeUnit)
    return TALOS_RT_INVALID_FRAME;
  frame.statement = statement;
  frame.statementUnavailable = false;
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_vpi_frame_unwind_process(talos_rt_context *context,
                                                  uint64_t logicalProcess,
                                                  uint64_t depth) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  auto alias = state->exportExecutors.find(logicalProcess);
  const bool exported = alias != state->exportExecutors.end();
  if (exported) {
    depth = std::max(depth, alias->second.baseDepth);
    logicalProcess = alias->second.source;
  }
  auto stack = state->frameStacks.find(logicalProcess);
  if (stack == state->frameStacks.end()) {
    if (!depth && !exported)
      state->frameCalls.erase(logicalProcess);
    // The importing source may already have been disabled while the export
    // executor was queued. Never reconstruct its exited prefix.
    return depth && !exported ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  }
  if (depth > stack->second.size())
    return exported ? TALOS_RT_OK : TALOS_RT_INVALID_FRAME;
  bool changed = depth != stack->second.size();
  while (stack->second.size() > depth) {
    state->frames.erase(stack->second.back());
    stack->second.pop_back();
  }
  if (stack->second.empty())
    state->frameStacks.erase(stack);
  if (!depth && !exported) {
    state->frameCalls.erase(logicalProcess);
  } else if (auto calls = state->frameCalls.find(logicalProcess);
             calls != state->frameCalls.end()) {
    for (auto &call : calls->second) {
      if (call.parent && !state->frames.count(call.parent))
        call.phase = VPIFrameCallPhase::Cancelled;
      else if (call.phase == VPIFrameCallPhase::Entered &&
               !state->frames.count(call.callee))
        call.phase = VPIFrameCallPhase::Completed;
    }
  }
  if (changed)
    ++state->frameGeneration;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_unwind(talos_rt_context *context, uint64_t depth) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  return talos_rt_vpi_frame_unwind_process(
      context, context->activeLogicalProcessToken, depth);
}

talos_rt_status talos_rt_vpi_frame_depth_process(talos_rt_context *context,
                                                 uint64_t logicalProcess,
                                                 uint64_t *outDepth) {
  if (outDepth)
    *outDepth = 0;
  if (!context || !outDepth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  logicalProcess = sourceThread(state, logicalProcess);
  auto stack = state->frameStacks.find(logicalProcess);
  if (stack != state->frameStacks.end())
    *outDepth = stack->second.size();
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_depth(talos_rt_context *context, uint64_t *outDepth) {
  if (outDepth)
    *outDepth = 0;
  if (!context || !outDepth)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  return talos_rt_vpi_frame_depth_process(
      context, context->activeLogicalProcessToken, outDepth);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_frame_leave(talos_rt_context *context, uint64_t activation) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return activation ? TALOS_RT_INVALID_FRAME : TALOS_RT_OK;
  const uint64_t process =
      sourceThread(state, context->activeLogicalProcessToken);
  if (!activation || topFrame(state, process) != activation)
    return TALOS_RT_INVALID_FRAME;
  // A resolution or initializer call may have no procedural parent. Its normal
  // return must retain the completed ticket until the generated caller reaches
  // call_finish; abrupt process unwinding still discards every pending call.
  if (state->frameStacks.at(process).size() == 1) {
    auto calls = state->frameCalls.find(process);
    if (calls != state->frameCalls.end() && !calls->second.empty()) {
      auto &call = calls->second.back();
      if (!call.parent && call.callee == activation &&
          call.phase == VPIFrameCallPhase::Entered) {
        state->frames.erase(activation);
        state->frameStacks.erase(process);
        call.phase = VPIFrameCallPhase::Completed;
        ++state->frameGeneration;
        return TALOS_RT_OK;
      }
    }
  }
  return talos_rt_vpi_frame_unwind_process(
      context, process, state->frameStacks.at(process).size() - 1);
}

/// Delivers cbInteractiveScopeChange for a $scope (D.11). Reached only through
/// VPIState::announceInteractiveScope, so a build that never starts VPI does
/// not link the name lookup and what it reaches.
static void announceInteractiveScope(VPIState *state,
                                     const std::string &path) noexcept {
  // IEEE 1800-2023 38.36.3: obj is a handle to the new scope. The lookup is
  // the runtime's, not an application call: it neither changes the error
  // status vpi_chk_error reports nor delivers cbPLIError.
  struct RuntimeLookup {
    VPIState *state;
    const int level;
    const std::string message;
    const std::string code;
    explicit RuntimeLookup(VPIState *state)
        : state(state), level(state->errorLevel), message(state->errorMessage),
          code(state->errorCode) {
      ++state->callDepth;
    }
    ~RuntimeLookup() {
      --state->callDepth;
      state->errorLevel = level;
      state->errorMessage = message;
      state->errorCode = code;
    }
  };
  if (state->scopeChangeCallbacks == 0 || state->deliveringScopeChange)
    return;
  TALOS_RT_TRY {
    std::string name = path;
    vpiHandle scope = nullptr;
    {
      RuntimeLookup lookup(state);
      scope = vpi_handle_by_name(name.data(), nullptr);
    }
    // The handle is valid during the callbacks. A scope vpi_handle_by_name
    // cannot find (D.11 allows any named block, but blocks inside procedures
    // are reached only through their statements) still changes: obj is then
    // NULL.
    state->deliveringScopeChange = true;
    (void)dispatchOutsideCall(state, cbInteractiveScopeChange, scope);
    state->deliveringScopeChange = false;
    if (scope) {
      RuntimeLookup release(state);
      (void)vpi_release_handle(scope);
    }
  }
  TALOS_RT_CATCH_ALL { state->deliveringScopeChange = false; }
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_startup(talos_rt_context *context, const char *const *modules,
                        uint64_t moduleCount) {
  if (!context || (moduleCount != 0 && !modules) || context->vpiState ||
      boundState())
    return TALOS_RT_INVALID_ARGUMENT;
  if (!activeSlot) {
    TALOS_RT_TRY { activeSlotOwner = std::make_shared<VPIActiveSlot>(); }
    TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
    activeSlot = activeSlotOwner.get();
  }
  if (!context->execution ||
      (context->execution->flags & TALOS_RT_EXECUTION_VPI_READ) == 0)
    return TALOS_RT_PERMISSION_DENIED;
  std::unique_ptr<VPIState> state;
  TALOS_RT_TRY { state = std::make_unique<VPIState>(); }
  TALOS_RT_CATCH_ALL { return TALOS_RT_OUT_OF_MEMORY; }
  state->context = context;
  state->ownerSlot = activeSlotOwner;
  state->simulationThread = TalosContextMutex::threadTag();
  state->announceInteractiveScope = announceInteractiveScope;
  state->noteSharedPuts = std::getenv("TALOS_RT_VERIFY_SHARED_PUTS") != nullptr;
  activeSlot->state.store(state.get(), std::memory_order_release);
  ActiveStateGuard bindingGuard(state.get());
  for (uint64_t moduleIndex = 0; moduleIndex != moduleCount; ++moduleIndex) {
    const char *name = modules[moduleIndex];
    if (!name || !*name)
      return TALOS_RT_INVALID_ARGUMENT;
#if !defined(TALOS_RT_VPI_DYNAMIC_STARTUP)
    // Same status as a failed dlopen, because that is what happened from the
    // caller's side; the message carries the reason it can never succeed here.
    setError(state.get(),
             "loading VPI startup modules requires a dynamic loader, which "
             "this target does not provide",
             vpiSystem);
    return TALOS_RT_IO_ERROR;
#else
#if defined(_WIN32)
    std::wstring moduleName;
    TALOS_RT_TRY { moduleName = std::filesystem::u8path(name).wstring(); }
    TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(0, moduleName.c_str(), &module)) {
      std::string diagnostic = std::system_category().message(GetLastError());
      setError(state.get(), diagnostic.c_str(), vpiSystem);
      return TALOS_RT_IO_ERROR;
    }
    std::unique_ptr<void, DynamicModuleCloser> moduleGuard(module);
    void *symbol = reinterpret_cast<void *>(
        GetProcAddress(module, "vlog_startup_routines"));
    if (!symbol) {
      setError(state.get(), "VPI startup table is missing", vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(symbol, &region, sizeof(region)) ||
        region.State != MEM_COMMIT ||
        (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        reinterpret_cast<uintptr_t>(symbol) % alignof(void *) != 0) {
      setError(state.get(), "VPI startup table is not readable");
      return TALOS_RT_INVALID_DESIGN;
    }
    if (region.AllocationBase != static_cast<void *>(module)) {
      setError(state.get(), "VPI startup table belongs to a different module",
               vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
    size_t available =
        region.RegionSize - (static_cast<const char *>(symbol) -
                             static_cast<const char *>(region.BaseAddress));
    size_t entries = std::min<size_t>(available / sizeof(void *), 65536);
    if (!entries) {
      setError(state.get(), "VPI startup table has no bounded PE storage");
      return TALOS_RT_INVALID_DESIGN;
    }
#else
    int loaderFlags = RTLD_LAZY | RTLD_NOLOAD;
#if defined(__APPLE__)
    loaderFlags |= RTLD_FIRST;
#endif
    void *module = dlopen(name, loaderFlags);
    if (!module) {
      setError(state.get(), dlerror(), vpiSystem);
      return TALOS_RT_IO_ERROR;
    }
    std::unique_ptr<void, DynamicModuleCloser> moduleGuard(module);
    dlerror();
    void *symbol = dlsym(moduleGuard.get(), "vlog_startup_routines");
    const char *symbolError = dlerror();
    if (!symbol || symbolError) {
      setError(state.get(),
               symbolError ? symbolError : "VPI startup table is missing",
               vpiSystem);
      return TALOS_RT_INVALID_DESIGN;
    }
#if defined(__APPLE__)
    mach_vm_address_t address = reinterpret_cast<uintptr_t>(symbol);
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t region{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t memoryObject = MACH_PORT_NULL;
    kern_return_t status = mach_vm_region(
        mach_task_self(), &address, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&region), &count, &memoryObject);
    if (memoryObject != MACH_PORT_NULL)
      mach_port_deallocate(mach_task_self(), memoryObject);
    uintptr_t table = reinterpret_cast<uintptr_t>(symbol);
    if (status != KERN_SUCCESS || !(region.protection & VM_PROT_READ) ||
        table < address || table - address >= size ||
        table % alignof(void *) != 0) {
      setError(state.get(), "VPI startup table has no readable Mach-O storage");
      return TALOS_RT_INVALID_DESIGN;
    }
    size_t entries =
        std::min<size_t>((size - (table - address)) / sizeof(void *), 65536);
#else
    size_t entries = 0;
    Dl_info addressInfo{};
    void *extra = nullptr;
    if (dladdr1(symbol, &addressInfo, &extra, RTLD_DL_SYMENT) != 0 && extra) {
      link_map *loadedModule = nullptr;
      void *tableModule = nullptr;
      if (dlinfo(module, RTLD_DI_LINKMAP, &loadedModule) != 0 ||
          dladdr1(symbol, &addressInfo, &tableModule, RTLD_DL_LINKMAP) == 0 ||
          !loadedModule || tableModule != loadedModule) {
        setError(state.get(), "VPI startup table belongs to a different module",
                 vpiSystem);
        return TALOS_RT_INVALID_DESIGN;
      }
      const auto *elfSymbol = static_cast<const Elf64_Sym *>(extra);
      entries = static_cast<size_t>(elfSymbol->st_size / sizeof(void *));
    }
    if (entries == 0 || entries > 65536) {
      setError(state.get(), "VPI startup table has no bounded ELF symbol size");
      return TALOS_RT_INVALID_DESIGN;
    }
#endif
#endif
    auto *routines = static_cast<void (**)(void)>(symbol);
    bool terminated = false;
    bool routineFailed = false;
    for (size_t index = 0; index != entries; ++index) {
      if (!routines[index]) {
        terminated = true;
        break;
      }
      TALOS_RT_TRY { routines[index](); }
      TALOS_RT_CATCH_ALL {
        setError(state.get(), "VPI startup routine raised an exception",
                 vpiInternal);
        routineFailed = true;
        break;
      }
      if (state->unsupportedStartup)
        break;
    }
    if (!terminated || routineFailed || state->unsupportedStartup) {
      if (!terminated && !routineFailed)
        setError(state.get(), "VPI startup table is not null terminated");
      return TALOS_RT_INVALID_DESIGN;
    }
#endif
  }
  state->phase = VPIPhase::BeforeEndCompile;
  // Ownership moves only after all startup modules have succeeded.
  context->vpiState = state.release();
  bindingGuard.release();
  return TALOS_RT_OK;
}

// A callback may make further VPI calls, including nested callbacks. Keep the
// running call scoped independently of any handle the application holds.
class ActiveUserTask {
public:
  ActiveUserTask(VPIState &state, uint32_t slot)
      : state(state), previous(std::exchange(state.activeUserTask, slot)) {}
  ~ActiveUserTask() { state.activeUserTask = previous; }
  ActiveUserTask(const ActiveUserTask &) = delete;
  ActiveUserTask &operator=(const ActiveUserTask &) = delete;

private:
  VPIState &state;
  uint32_t previous;
};

// The bound site of a user-defined system task call handle.
VPIUserTaskSite *userTaskForHandle(__vpiHandle *handle) {
  if (!handle || handle->form != VPIObjectForm::Design)
    return nullptr;
  VPIState &state = *handle->owner;
  if (state.userTasksByCursor.empty())
    return nullptr;
  uint64_t offset = handle->cursor.offset;
  auto found = std::lower_bound(
      state.userTasksByCursor.begin(), state.userTasksByCursor.end(), offset,
      [&](uint32_t slot, uint64_t value) {
        return state.userTasks[slot].cursor.offset < value;
      });
  if (found == state.userTasksByCursor.end())
    return nullptr;
  VPIUserTaskSite &site = state.userTasks[*found];
  return site.cursor.offset == offset ? &site : nullptr;
}

talos_rt_status applyCompiletfTermination(VPIState &state, uint32_t slot,
                                         VPIState::CompiletfTermination request) {
  bool finish = request.operation == vpiFinish;
  // Match the HDL termination diagnostic at time zero (IEEE 1800-2023
  // 20.2, Table 20-1, lines 40758–40768). Use the SV call site's provenance.
  if (request.diagnostic != 0) {
    const uint8_t *file = nullptr;
    uint64_t fileSize = 0;
    uint32_t line = 0, column = 0;
    const char *name = finish ? "$finish" : "$stop";
    if (talos_rt_cached_design_source(state.context,
                                      state.userTasks[slot].cursor, &file,
                                      &fileSize, &line, &column) != TALOS_RT_OK ||
        fileSize == 0) {
      std::fprintf(stderr, "%s: <unknown>:0: simulation time 0\n", name);
    } else {
      std::fprintf(stderr, "%s: %.*s:%u: simulation time 0\n", name,
                   static_cast<int>(std::min<uint64_t>(fileSize, INT_MAX)),
                   reinterpret_cast<const char *>(file), line);
    }
  }
  return finish ? talos_rt_v1_scheduler_finish(state.context, request.diagnostic)
                : talos_rt_v1_scheduler_stop(state.context, request.diagnostic);
}

talos_rt_status invokeUserSystemTask(VPIState &state, uint32_t slot,
                                     bool compiling) {
  const VPISystemTf &registration = *state.userTasks[slot].registration;
  auto routine = compiling ? registration.compiletf : registration.calltf;
  if (!routine)
    return TALOS_RT_OK;
  talos_rt_status status = TALOS_RT_OK;
  ++state.callbackDepth;
  {
    ManagedRunHoldPause pause;
    ApplicationCallback running(&state, /*ofCall=*/true);
    // IEEE 1800-2023 37.42 detail 3: the task invoked this routine. A
    // value-change callback dispatched after it returns has no such call.
    ActiveUserTask active(state, slot);
    // IEEE 1800-2023 36.8.4: user_data is the routine's only argument. The
    // routine's C return value carries nothing for a task.
    TALOS_RT_TRY { (void)routine(registration.userData); }
    TALOS_RT_CATCH_ALL {
      const char *message = compiling ? "VPI compiletf raised an exception"
                                      : "VPI calltf raised an exception";
      setError(&state, message, vpiInternal);
      setLastError(state.context, message);
      status = TALOS_RT_FATAL;
    }
  }
  runPendingReset(&state);
  --state.callbackDepth;
  if (compiling) {
    auto request = std::exchange(state.compiletfTermination, std::nullopt);
    return request && status == TALOS_RT_OK
               ? applyCompiletfTermination(state, slot, *request)
               : status;
  }
  if (status != TALOS_RT_OK)
    return status;
  // Value changes the routine made are delivered once it returns, as after
  // an imported DPI call.
  return talos_rt_vpi_after_client_return(state.context, status);
}

// IEEE 1800-2023 38.36.3: "For cbUnresolvedSystf, user_data shall point to
// the name of the unresolved task or system function."
talos_rt_status dispatchUnresolvedSystf(VPIState &state, std::string &name) {
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state.callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(&state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  talos_rt_status status = TALOS_RT_OK;
  ++state.callbackDepth;
  for (uint64_t id : scheduled) {
    auto found = state.callbacks.find(id);
    if (found == state.callbacks.end() ||
        found->second.reason != cbUnresolvedSystf)
      continue;
    s_cb_data invocation{};
    invocation.reason = cbUnresolvedSystf;
    invocation.cb_rtn = found->second.routine;
    invocation.user_data = name.data();
    ManagedRunHoldPause pause;
    {
      ApplicationCallback running(&state, /*ofCall=*/true);
      TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
      TALOS_RT_CATCH_ALL {
        setError(&state, "VPI callback raised an exception", vpiInternal);
        status = TALOS_RT_FATAL;
      }
    }
    runPendingReset(&state);
  }
  --state.callbackDepth;
  return status;
}

// IEEE 1800-2023 36.9.1: startup routines register the user-defined system
// tasks; bind each source call to its registration, then run every compiletf
// once per call site (36.8.2) before cbEndOfCompile (36.10.2).
talos_rt_status compileUserSystemTasks(VPIState &state) {
  std::vector<VPISystemCallSite> sites;
  talos_rt_status status =
      talos_rt_cached_vpi_system_call_sites(state.context, sites);
  if (status != TALOS_RT_OK)
    return status;
  auto fail = [&](std::string message, talos_rt_status failure) {
    setError(&state, message.c_str(), vpiError);
    setLastError(state.context, std::move(message));
    return failure;
  };
  TALOS_RT_TRY {
    std::vector<std::string_view> names(sites.size());
    for (size_t index = 0; index != sites.size(); ++index) {
      VPIFixedPropertyValue name{};
      if (talos_rt_cached_vpi_fixed_property(state.context, sites[index].cursor,
                                             vpiName, &name) != TALOS_RT_OK ||
          !name.stringData || !name.stringSize)
        return TALOS_RT_INVALID_DESIGN;
      // Fixed-property string lengths come from std::string_view::size().
      names[index] = {reinterpret_cast<const char *>(name.stringData),
                      static_cast<size_t>(name.stringSize)};
    }
    // The registrations of a name, at most two: a second one makes the name
    // ambiguous.
    auto lookup = [&](std::string_view name) {
      std::array<const VPISystemTf *, 2> matches{};
      size_t count = 0;
      for (uint64_t id : state.systemTfOrder)
        if (auto found = state.systemTfs.find(id);
            found != state.systemTfs.end() && found->second.name == name &&
            count != matches.size())
          matches[count++] = &found->second;
      return matches;
    };
    // 36.3.2: a registration under a built-in name shall override the
    // built-in. Slang keeps the built-in bound (tmp/slang-upstream/ISSUES.md
    // row 2), so say so for each one this design calls.
    std::vector<std::string_view> overridden;
    size_t userTaskCount = 0;
    for (size_t index = 0; index != sites.size(); ++index) {
      if (sites[index].userTaskSlot != UINT32_MAX) {
        ++userTaskCount;
        continue;
      }
      if (lookup(names[index])[0] &&
          std::find(overridden.begin(), overridden.end(), names[index]) ==
              overridden.end())
        overridden.push_back(names[index]);
    }
    for (std::string_view name : overridden)
      std::fprintf(stderr,
                   "warning: VPI registration of %.*s does not override the "
                   "built-in system task or function of that name; the "
                   "built-in runs\n",
                   static_cast<int>(name.size()), name.data());
    if (!userTaskCount)
      return TALOS_RT_OK;

    // 38.36.3: a cbUnresolvedSystf callback may register a name the source
    // uses but no startup routine registered.
    std::vector<std::string> unresolved;
    for (size_t index = 0; index != sites.size(); ++index)
      if (sites[index].userTaskSlot != UINT32_MAX && !lookup(names[index])[0] &&
          std::find(unresolved.begin(), unresolved.end(), names[index]) ==
              unresolved.end())
        unresolved.emplace_back(names[index]);
    for (std::string &name : unresolved) {
      status = dispatchUnresolvedSystf(state, name);
      if (status != TALOS_RT_OK)
        return status;
    }

    std::vector<VPIUserTaskSite> bound(userTaskCount);
    std::string failures;
    for (size_t index = 0; index != sites.size(); ++index) {
      const VPISystemCallSite &site = sites[index];
      if (site.userTaskSlot == UINT32_MAX)
        continue;
      if (site.userTaskSlot >= bound.size())
        return TALOS_RT_INVALID_DESIGN;
      auto [registration, another] = lookup(names[index]);
      const char *problem = nullptr;
      if (!registration)
        problem = "has no VPI registration";
      else if (another)
        problem = "has more than one VPI registration";
      else if (registration->type != vpiSysTask)
        problem = "is registered as a system function; calling one as a "
                  "task is not supported";
      if (problem) {
        std::string line = "user-defined system task ";
        line.append(names[index]);
        line += ' ';
        line += problem;
        if (failures.find(line) == std::string::npos) {
          if (!failures.empty())
            failures += '\n';
          failures += line;
        }
        continue;
      }
      bound[site.userTaskSlot] = {registration, site.cursor, site.isStatement,
                                  nullptr};
    }
    if (!failures.empty())
      return fail(std::move(failures), TALOS_RT_ARGUMENT_MISMATCH);
    std::vector<uint32_t> byCursor(bound.size());
    for (uint32_t slot = 0; slot != byCursor.size(); ++slot)
      byCursor[slot] = slot;
    std::sort(byCursor.begin(), byCursor.end(),
              [&](uint32_t lhs, uint32_t rhs) {
                return bound[lhs].cursor.offset < bound[rhs].cursor.offset;
              });
    state.userTasks = std::move(bound);
    state.userTasksByCursor = std::move(byCursor);
    // Their calltfs run when the design calls them, inside generated writers.
    if (!state.userTasks.empty()) {
      ContextMutexLock lock(state.context);
      talos_rt_vpi_applications_may_run_unlocked(state.context);
    }
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(&state, "could not bind user-defined system tasks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setError(&state, "could not bind user-defined system tasks", vpiInternal);
    return TALOS_RT_FATAL;
  }

  state.phase = VPIPhase::CompilingSystemTasks;
  for (uint32_t slot = 0; slot != state.userTasks.size(); ++slot) {
    status = invokeUserSystemTask(state, slot, /*compiling=*/true);
    if (status != TALOS_RT_OK)
      return status;
  }
  state.phase = VPIPhase::BeforeEndCompile;
  return TALOS_RT_OK;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_end_compile(talos_rt_context *context) {
  // A failed startup leaves no state; the generated main goes on to report
  // its status.
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::BeforeEndCompile)
    return TALOS_RT_INVALID_ARGUMENT;
  talos_rt_status status = compileUserSystemTasks(*state);
  if (status != TALOS_RT_OK) {
    state->phase = VPIPhase::Ended;
    return status;
  }
  state->phase = VPIPhase::EndCompile;
  status = dispatchLifecycle(state, cbEndOfCompile);
  state->phase = VPIPhase::BeforeStartSimulation;
  return status;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_user_system_task(talos_rt_context *context, uint32_t slot) {
  VPIState *state = currentState();
  if (!context || !state || context->vpiState != state ||
      slot >= state->userTasks.size())
    return TALOS_RT_INVALID_DESIGN;
  ContextTransaction transaction(context);
  if (state->phase != VPIPhase::Running)
    return TALOS_RT_INVALID_LIFECYCLE;
  UnheldApplicationCall caller(context);
  return invokeUserSystemTask(*state, slot, /*compiling=*/false);
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_start_simulation(talos_rt_context *context) {
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::BeforeStartSimulation)
    return TALOS_RT_INVALID_ARGUMENT;
  state->phase = VPIPhase::StartSimulation;
  // IEEE 1800-2023 38.36.3: a run that $reset started ends the reset once the
  // initial values are in place, before any procedure runs.
  talos_rt_status status = TALOS_RT_OK;
  if (talos_rt_reset_count() > 0) {
    status = dispatchLifecycle(state, cbEndOfReset);
    // D.8: a zero or omitted stop_value enters interactive mode after the
    // reset, which a batch run leaves at once.
    if (talos_rt_reset_interactive())
      deliverInteractive(state);
  }
  talos_rt_status startStatus = dispatchLifecycle(state, cbStartOfSimulation);
  if (status == TALOS_RT_OK)
    status = startStatus;
  state->phase = VPIPhase::Running;
  return status;
}

extern "C" TALOS_VPI_EXPORT talos_rt_status
talos_rt_v1_vpi_end_simulation(talos_rt_context *context) {
  if (!context || !context->vpiState || context->vpiState != currentState())
    return TALOS_RT_INVALID_ARGUMENT;
  ContextTransaction transaction(context);
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->phase != VPIPhase::Running)
    return TALOS_RT_INVALID_ARGUMENT;
  state->phase = VPIPhase::EndSimulation;
#if TALOS_RT_VPI_SIGNALS
  // The end of the simulation is the last safe point for a signal that
  // arrived after the last time slot started (38.36.3); timers registered
  // there are refused, as in cbEndOfSimulation.
  talos_rt_status signalStatus = deliverPendingSignals(state);
#endif
  talos_rt_status status = dispatchLifecycle(state, cbEndOfSimulation);
#if TALOS_RT_VPI_SIGNALS
  if (signalStatus != TALOS_RT_OK)
    status = signalStatus;
#endif
  state->phase = VPIPhase::Ended;
  return status;
}

extern "C" TALOS_VPI_EXPORT void
talos_rt_v1_vpi_shutdown(talos_rt_context *context) {
  if (!context || !context->vpiState)
    return;
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state->callbackDepth != 0) {
    setError(state, "VPI shutdown is not allowed from a VPI callback");
    return;
  }
  shutdownValueChangeCallbacks(state);
  if (state->runtimeObserverCallbacks != 0) {
    state->runtimeObserverCallbacks = 0;
    ContextMutexLock lock(context);
    talos_rt_aot_observation_demand_changed_unlocked(context, false);
  }
#if TALOS_RT_VPI_SIGNALS
  // Signals go back to the actions they had before VPI watched them.
  for (int signal = 1; signal <= 64; ++signal)
    while (state->signalWatches[signal].callbacks != 0)
      unwatchSignal(state, signal);
#endif
  context->vpiState = nullptr;
  context->preponedSlotHooks &= ~kVPINextTimeSlotHook;
  context->nextVPITimeCallback.reset();
  context->nextVPISyncCallback.reset();
  refreshHandoffHook(context);
  clearActiveState(state);
  delete state;
}

namespace {

constexpr PLI_UINT32 vpiFileDescriptorBit = PLI_UINT32{1} << 31;

struct MCDFileID {
  uint64_t volume;
  std::array<uint64_t, 2> index;

  bool hasFileIndex() const { return index[0] || index[1]; }
  bool operator==(const MCDFileID &other) const {
    return volume == other.volume && index == other.index;
  }
};

// A provider can expose a file without supplying an index. Resolve the two
// existing pathnames so dot components and symlinks follow filesystem rules.
bool sameMCDPath(std::string_view left, std::string_view right) noexcept {
  if (left == right)
    return true;
  TALOS_RT_TRY {
    std::error_code error;
    auto first = std::filesystem::canonical(left, error);
    if (error)
      return false;
    auto second = std::filesystem::canonical(right, error);
    return !error && first == second;
  }
  TALOS_RT_CATCH_ALL { return false; }
}

#if defined(_WIN32)
std::optional<MCDFileID> mcdFileID(HANDLE handle) {
  if (handle == INVALID_HANDLE_VALUE)
    return std::nullopt;
  // ReFS needs all 128 bits to distinguish files on the same volume.
  FILE_ID_INFO info{};
  if (GetFileInformationByHandleEx(handle, FileIdInfo, &info, sizeof(info))) {
    MCDFileID id{info.VolumeSerialNumber, {}};
    static_assert(sizeof(id.index) == sizeof(info.FileId.Identifier));
    std::memcpy(id.index.data(), info.FileId.Identifier, sizeof(id.index));
    return id;
  }
  DWORD error = GetLastError();
  if (error != ERROR_NOT_SUPPORTED && error != ERROR_INVALID_PARAMETER &&
      error != ERROR_INVALID_FUNCTION)
    return std::nullopt;
  BY_HANDLE_FILE_INFORMATION legacy{};
  if (!GetFileInformationByHandle(handle, &legacy))
    return std::nullopt;
  uint64_t index =
      (uint64_t{legacy.nFileIndexHigh} << 32) | legacy.nFileIndexLow;
  return MCDFileID{legacy.dwVolumeSerialNumber, {index, 0}};
}

std::optional<MCDFileID> mcdFileID(const char *path) {
  HANDLE file =
      CreateFileA(path, FILE_READ_ATTRIBUTES,
                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) {
    DWORD error = GetLastError();
    if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
      return std::nullopt;
    return MCDFileID{};
  }
  auto id = mcdFileID(file);
  CloseHandle(file);
  return id.value_or(MCDFileID{});
}

std::optional<MCDFileID> mcdFileID(FILE *stream) {
  return mcdFileID(reinterpret_cast<HANDLE>(_get_osfhandle(_fileno(stream))));
}

#else
std::optional<MCDFileID> mcdFileID(const char *path) {
  struct stat info;
  if (::stat(path, &info) != 0) {
    if (errno == ENOENT || errno == ENOTDIR)
      return std::nullopt;
    return MCDFileID{};
  }
  return MCDFileID{static_cast<uint64_t>(info.st_dev),
                   {static_cast<uint64_t>(info.st_ino), 0}};
}

std::optional<MCDFileID> mcdFileID(FILE *stream) {
  struct stat info;
  if (::fstat(fileno(stream), &info) != 0)
    return std::nullopt;
  return MCDFileID{static_cast<uint64_t>(info.st_dev),
                   {static_cast<uint64_t>(info.st_ino), 0}};
}

#endif

// Bit zero of the mask selects both stdout and the active log.
// Keep the streams locked through the operation so an SV close cannot
// invalidate a FILE between checking the descriptor and using it.
template <typename Action>
PLI_INT32 visitMCDOutputs(VPIState *state, PLI_UINT32 mcd, bool flush,
                          Action action) {
  if (!mcd || (mcd & vpiFileDescriptorBit)) {
    setError(state, "expected a VPI multichannel output descriptor");
    return EOF;
  }
  ContextMutexLock lock(state->context);
  auto &channels = state->context->mcd;
  bool log = (mcd & 1) && state->context->logFile &&
             (flush || !state->context->logPaused);
  bool broadcast = log || (mcd & (mcd - 1));
  bool failed = false;
  int result = 0;
  auto visit = [&](FILE *stream) {
    if (!stream || (result = action(stream, broadcast)) < 0)
      failed = true;
  };
  for (size_t bit = 0; bit < channels.size(); ++bit)
    if (mcd & (PLI_UINT32{1} << bit))
      visit(channels[bit].stream);
  if (log)
    visit(state->context->logFile);
  if (failed) {
    setError(state, "could not write or flush a VPI output channel");
    return EOF;
  }
  return result;
}

using MCDText = std::unique_ptr<char, decltype(&std::free)>;

// Render a broadcast once because %n can change the data formatted by %s.
// Every selected channel must receive the same bytes.
int formatMCDBroadcast(MCDText &text, const char *format, va_list arguments) {
#if defined(_WIN32)
  // An enabled %n needs a single pass on Windows too. Open exclusively in
  // the user's temporary directory and have the CRT delete the file on close.
  wchar_t name[L_tmpnam_s];
  if (_wtmpnam_s(name, L_tmpnam_s) != 0)
    return EOF;
  FILE *buffer = _wfopen(name, L"w+bxTDN");
#else
  char *bytes = nullptr;
  size_t size = 0;
  FILE *buffer = open_memstream(&bytes, &size);
#endif
  if (!buffer)
    return EOF;
  va_list copy;
  va_copy(copy, arguments);
  int count = std::vfprintf(buffer, format, copy);
  va_end(copy);
#if defined(_WIN32)
  if (count > 0) {
    size_t size = static_cast<size_t>(count);
    text.reset(static_cast<char *>(std::malloc(size)));
    if (!text || std::fseek(buffer, 0, SEEK_SET) != 0 ||
        std::fread(text.get(), 1, size, buffer) != size)
      count = EOF;
  }
#endif
  if (std::fclose(buffer) != 0)
    count = EOF;
#if !defined(_WIN32)
  text.reset(bytes);
  if (count >= 0 &&
      (static_cast<size_t>(count) != size || (count > 0 && !text)))
    return EOF;
#endif
  return count;
}

} // namespace

extern "C" TALOS_VPI_EXPORT PLI_UINT32 vpi_mcd_open(PLI_BYTE8 *fileName) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  if (!fileName || !*fileName) {
    setError(state, "VPI file name is missing");
    return 0;
  }
  std::string_view name(fileName);
  ContextMutexLock lock(state->context);
  // 38.27 preserves the descriptor of a file already open through $fopen,
  // including its FD tag. Match the open file even through a pathname alias.
  if (auto id = mcdFileID(fileName)) {
    auto matches = [&](const FileEntry &entry) {
      if (!entry.stream)
        return false;
      if (id->hasFileIndex()) {
        auto openID = mcdFileID(entry.stream);
        if (openID && openID->hasFileIndex())
          return *openID == *id;
      }
      return sameMCDPath(entry.name, name);
    };
    for (size_t bit = 1; bit < state->context->mcd.size(); ++bit)
      if (matches(state->context->mcd[bit]))
        return PLI_UINT32{1} << bit;
    for (size_t index = 3; index < state->context->files.size(); ++index)
      if (matches(state->context->files[index]))
        return vpiFileDescriptorBit | static_cast<PLI_UINT32>(index);
  }
  uint32_t descriptor = 0;
  if (talos_rt_v1_file_open_mcd(state->context, name.data(), name.size(),
                                &descriptor) != TALOS_RT_OK)
    setError(state, "could not open VPI output file");
  return descriptor;
}

extern "C" TALOS_VPI_EXPORT PLI_UINT32 vpi_mcd_close(PLI_UINT32 descriptor) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return descriptor;
  talos_rt_context *context = state->context;
  ContextMutexLock lock(context);
  PLI_UINT32 unclosed = 0;
  bool closeError = false;
  auto closeOne = [&](PLI_UINT32 selected, const FileEntry &file) {
    // Preserve the live descriptor if buffered output could not be flushed.
    if (!file.stream ||
        (file.writable &&
         talos_rt_v1_file_flush(context, selected) != TALOS_RT_OK)) {
      unclosed |= selected;
      return;
    }
    if (talos_rt_v1_file_close(context, selected) != TALOS_RT_OK) {
      closeError = true;
      // fclose can report an error after consuming the stream. Only a slot
      // that still owns its stream can be retried by the caller.
      if (file.stream)
        unclosed |= selected;
    }
  };
  if (descriptor & vpiFileDescriptorBit) {
    size_t index = descriptor & ~vpiFileDescriptorBit;
    if (index < 3 || index >= context->files.size())
      unclosed = descriptor;
    else
      closeOne(descriptor, context->files[index]);
  } else {
    // 38.24 returns exactly the unclosed bits, including reserved channel 1.
    unclosed = descriptor & 1;
    for (size_t bit = 1; bit < context->mcd.size(); ++bit) {
      PLI_UINT32 channel = PLI_UINT32{1} << bit;
      if (descriptor & channel)
        closeOne(channel, context->mcd[bit]);
    }
  }
  if (unclosed || closeError)
    setError(state, "error closing one or more VPI file channels");
  return unclosed;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_flush(PLI_UINT32 mcd) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return EOF;
  return visitMCDOutputs(state, mcd, /*flush=*/true, [](FILE *stream, bool) {
    return std::fflush(stream);
  });
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_vprintf(PLI_UINT32 mcd,
                                                      PLI_BYTE8 *format,
                                                      va_list arguments) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return EOF;
  if (!format) {
    setError(state, "VPI output format is null");
    return EOF;
  }
  MCDText text(nullptr, &std::free);
  int length = 0;
  bool formatted = false;
  return visitMCDOutputs(
      state, mcd, /*flush=*/false, [&](FILE *stream, bool broadcast) {
#if defined(_WIN32)
        broadcast =
            broadcast && _get_printf_count_output() && std::strchr(format, 'n');
#endif
        if (broadcast) {
          if (!formatted) {
            formatted = true;
            length = formatMCDBroadcast(text, format, arguments);
          }
          if (length <= 0)
            return length;
          size_t size = static_cast<size_t>(length);
          return std::fwrite(text.get(), 1, size, stream) == size ? length
                                                                  : EOF;
        }
        va_list copy;
        va_copy(copy, arguments);
        int count = std::vfprintf(stream, format, copy);
        va_end(copy);
        return count;
      });
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_mcd_printf(PLI_UINT32 mcd,
                                                     PLI_BYTE8 *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int result = vpi_mcd_vprintf(mcd, format, arguments);
  va_end(arguments);
  return result;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_vprintf(PLI_BYTE8 *format,
                                                  va_list arguments) {
  return vpi_mcd_vprintf(1, format, arguments);
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_printf(PLI_BYTE8 *format, ...) {
  va_list arguments;
  va_start(arguments, format);
  int result = vpi_vprintf(format, arguments);
  va_end(arguments);
  return result;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_flush(void) {
  VPICallScope vpiCallScope;
  return requireState() ? std::fflush(nullptr) : -1;
}

extern "C" TALOS_VPI_EXPORT void *vpi_get_userdata(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  // IEEE 1800-2023 38.14: the data stored on a system task call, whichever
  // handle to that call the application holds.
  if (auto *site = userTaskForHandle(handle))
    return site->userData;
  return handle ? handle->userData : nullptr;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_put_userdata(vpiHandle opaque,
                                                       void *data) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = validate(opaque);
  if (!handle)
    return 0;
  if (auto *site = userTaskForHandle(handle))
    site->userData = data;
  else
    handle->userData = data;
  return 1;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_get_vlog_info(p_vpi_vlog_info info) {
  VPICallScope vpiCallScope;
  static char product[] = "talos";
  static char version[] = TALOS_VERSION_STRING;
  static char tool[] = "talos";
  static char *toolOnly[] = {tool};
  // Extension: this routine also answers in startup routines, where IEEE
  // 1800-2023 36.10.2 allows only vpi_register_systf() and vpi_register_cb(),
  // and with no VPI context at all (--vpi=off, or a thread the simulator is
  // not running). It reads no model state (H.9.5 lets even a non-context DPI
  // import call it), and cocotb and UVM's DPI code read their options this
  // way.
  VPIState *state = currentState();
  if (!info)
    return 0;
  *info = {};
  if (!state) {
    // At most argc entries, so the count fits.
    InvocationArguments *arguments = talos_rt_process_invocation_arguments();
    if (arguments) {
      info->argc = static_cast<PLI_INT32>(arguments->pointers.size());
      info->argv = arguments->pointers.data();
    } else {
      info->argc = 1;
      info->argv = toolOnly;
    }
    info->product = product;
    info->version = version;
    return 1;
  }
  TALOS_RT_TRY {
    std::lock_guard<TalosContextMutex> lock(state->context->mutex);
    state->vlogArgumentScratch = state->context->vpiArguments;
    if (state->vlogArgumentScratch.empty())
      state->vlogArgumentScratch.emplace_back("talos");
    state->vlogArgumentPointers.clear();
    state->vlogArgumentPointers.reserve(state->vlogArgumentScratch.size());
    for (std::string &argument : state->vlogArgumentScratch)
      state->vlogArgumentPointers.push_back(argument.data());
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI invocation argument result is out of memory",
             vpiSystem);
    return 0;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI invocation arguments", vpiInternal);
    return 0;
  }
  if (state->vlogArgumentPointers.size() > static_cast<size_t>(INT32_MAX)) {
    setError(state, "VPI invocation argument count exceeds ABI", vpiSystem);
    return 0;
  }
  info->argc = static_cast<PLI_INT32>(state->vlogArgumentPointers.size());
  info->argv = state->vlogArgumentPointers.empty()
                   ? nullptr
                   : state->vlogArgumentPointers.data();
  info->product = product;
  info->version = version;
  return 1;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_get_data(PLI_INT32, PLI_BYTE8 *,
                                                   PLI_INT32) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  setError(state, "VPI save/restart data is unavailable", vpiNotice);
  return 0;
}

extern "C" TALOS_VPI_EXPORT PLI_BYTE8 *vpi_mcd_name(PLI_UINT32 descriptor) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return nullptr;
  TALOS_RT_TRY {
    ContextMutexLock lock(state->context);
    std::string_view name;
    if (!talos_rt_file_name_unlocked(state->context, descriptor, name)) {
      setError(state, "invalid or non-single-channel VPI file descriptor");
      return nullptr;
    }
    state->fileNameScratch.assign(name);
    return state->fileNameScratch.data();
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI file name result is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not retrieve VPI file name", vpiInternal);
    return nullptr;
  }
}

namespace {

// SV_COV_MODULE (IEEE 1800-2023 40.3.2.1): the instance itself, without the
// instances below it.
constexpr int32_t svCovModule = 10;

// IEEE 1800-2023 40.5.1: the SV_COV_* coverage type of a VPI coverage type.
std::optional<int32_t> coverageTypeFor(PLI_INT32 type) {
  switch (type) {
  case vpiAssertCoverage:
    return 20;
  case vpiFsmStateCoverage:
    return 21;
  case vpiStatementCoverage:
    return 22;
  case vpiToggleCoverage:
    return 23;
  default:
    return std::nullopt;
  }
}

// IEEE 1800-2023 40.5.3: start, stop, reset or check coverage of an instance
// as $coverage_control does. Statement, toggle and FSM coverage are
// controllable only per instance.
PLI_INT32 controlCoverage(VPIState *state, int32_t control, PLI_INT32 type,
                          vpiHandle object) {
  std::optional<int32_t> coverageType = coverageTypeFor(type);
  if (!coverageType) {
    setError(state, "VPI coverage control has an invalid coverage type");
    return 0;
  }
  __vpiHandle *handle = validate(object);
  if (!handle)
    return 0;
  PLI_INT32 objectType = vpiTypeForHandle(handle);
  if (objectType != vpiModule && objectType != vpiInterface &&
      objectType != vpiProgram) {
    setError(state, "VPI coverage control of this object is not supported",
             vpiNotice);
    return 0;
  }
  std::string path;
  if (!nameFor(handle, path))
    return 0;
  uint64_t scopeID = 0;
  int32_t status = 0;
  if (talos_rt_coverage_scope_for_path(state->context, path, scopeID) !=
          TALOS_RT_OK ||
      talos_rt_v1_coverage_control_instance(state->context, control,
                                            *coverageType, svCovModule, scopeID,
                                            &status) != TALOS_RT_OK) {
    setError(state, "VPI coverage control found no coverage for the instance",
             vpiNotice);
    return 0;
  }
  return status > 0 ? 1 : 0;
}

// IEEE 1800-2023 40.5.3: save or merge coverage as $coverage_save and
// $coverage_merge do.
PLI_INT32 persistCoverage(VPIState *state, bool save, PLI_INT32 type,
                          const char *name) {
  std::optional<int32_t> coverageType = coverageTypeFor(type);
  if (!coverageType || !name) {
    setError(state, "VPI coverage persistence has an invalid argument");
    return 0;
  }
  ManagedExecutionScope managed(state->context);
  talos_rt_gc_lane_v1 *lane = managed.getLane();
  talos_rt_string_v1 string = 0;
  int32_t status = 0;
  if (managed.getStatus() != TALOS_RT_OK || !lane ||
      talos_rt_v1_string_create(lane, name, std::strlen(name), &string) !=
          TALOS_RT_OK ||
      (save ? talos_rt_v1_coverage_database_save(state->context, *coverageType,
                                                 string, &status)
            : talos_rt_v1_coverage_database_merge(state->context, *coverageType,
                                                  string, &status)) !=
          TALOS_RT_OK) {
    setError(state, "VPI coverage persistence failed", vpiNotice);
    return 0;
  }
  return status > 0 ? 1 : 0;
}

} // namespace

void talos_rt_vpi_run_time_error(talos_rt_context *context,
                                 const char *message) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  // Callbacks run only on the thread that owns the VPI binding.
  if (!state || state != currentState() || state->runTimeErrorCallbacks == 0 ||
      state->deliveringErrorCallbacks)
    return;
  TALOS_RT_TRY {
    const std::string previousMessage = state->errorMessage;
    const std::string previousCode = state->errorCode;
    const int previousLevel = state->errorLevel;
    setError(state, message, vpiError, "TALOS_SIM");
    deliverErrorCallbacks(state, cbError);
    state->errorMessage = previousMessage;
    state->errorCode = previousCode;
    state->errorLevel = previousLevel;
  }
  TALOS_RT_CATCH_ALL {}
}

void talos_rt_vpi_reset_starting(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->resetStarting)
    return;
  state->resetStarting = true;
  (void)dispatchOutsideCall(state, cbStartOfReset);
  state->resetStarting = false;
#if TALOS_RT_VPI_SIGNALS
  // The next run starts from the actions this one inherited.
  setWatchedSignalActions(state, false);
#endif
}

void talos_rt_vpi_reset_failed(talos_rt_context *context) noexcept {
#if TALOS_RT_VPI_SIGNALS
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (state && state == currentState())
    setWatchedSignalActions(state, true);
#else
  (void)context;
#endif
}

void talos_rt_vpi_interactive_scope_changed(talos_rt_context *context,
                                            const std::string &path) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (state && state == currentState() && state->announceInteractiveScope)
    state->announceInteractiveScope(state, path);
}

void talos_rt_vpi_termination_reached(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->callbackDepth != 0)
    return;
  if (state->interactivePending) {
    state->interactivePending = false;
    deliverInteractive(state);
  }
  if (state->pendingReset)
    performPendingReset(state);
}

bool talos_rt_vpi_termination_pending(
    const talos_rt_context *context) noexcept {
  const auto *state =
      context ? static_cast<const VPIState *>(context->vpiState) : nullptr;
  return state && (state->interactivePending || state->pendingReset);
}

void talos_rt_vpi_stop_requested(talos_rt_context *context) noexcept {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  if (!state || state != currentState() || state->interactive)
    return;
  // IEEE 1800-2023 38.4: vpiStop executes $stop upon return of the
  // application routine; $stop itself ends its process first (20.2). Both
  // reach the scheduler's stop through the termination latch; final
  // procedures and cbEndOfSimulation are already past it.
  if (state->context->schedulerRunningFinals ||
      state->phase == VPIPhase::EndSimulation ||
      state->phase == VPIPhase::Ended) {
    deliverInteractive(state);
    return;
  }
  state->interactivePending = true;
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_control(PLI_INT32 operation, ...) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  va_list arguments;
  va_start(arguments, operation);
  PLI_INT32 result = 0;
  switch (operation) {
  case vpiStop:
  case vpiFinish: {
    uint32_t diagnostic = static_cast<uint32_t>(va_arg(arguments, PLI_INT32));
    // IEEE 1800-2023 36.10.2 (lines 65189–65209) restricts startup and
    // sizetf. During compiletf, defer $stop or $finish until the application
    // routine returns (38.4, lines 71257–71266), before time-zero processes.
    if (state->phase == VPIPhase::CompilingSystemTasks &&
        state->activeUserTask != UINT32_MAX) {
      state->compiletfTermination = VPIState::CompiletfTermination{
          operation, diagnostic};
      result = 1;
      break;
    }
    talos_rt_status status =
        operation == vpiFinish
            ? talos_rt_v1_scheduler_finish(state->context, diagnostic)
            : talos_rt_v1_scheduler_stop(state->context, diagnostic);
    result = status == TALOS_RT_OK;
    if (!result)
      setError(state, "VPI simulation control failed");
    break;
  }
  case vpiCoverageStart:
  case vpiCoverageStop:
  case vpiCoverageReset:
  case vpiCoverageCheck: {
    PLI_INT32 type = va_arg(arguments, PLI_INT32);
    vpiHandle object = va_arg(arguments, vpiHandle);
    result = controlCoverage(state, operation - vpiCoverageStart, type, object);
    break;
  }
  case vpiCoverageSave:
  case vpiCoverageMerge: {
    PLI_INT32 type = va_arg(arguments, PLI_INT32);
    const char *name = va_arg(arguments, const char *);
    result = persistCoverage(state, operation == vpiCoverageSave, type, name);
    break;
  }
  case vpiReset: {
    // IEEE 1800-2023 38.4: $reset (D.8) runs with the stop, reset and
    // diagnostic values "upon return of the application routine". As for
    // $reset itself, a zero stop_value enters (and at once leaves) the
    // interactive mode after the reset; no diagnostics are displayed.
    PLI_INT32 stopValue = va_arg(arguments, PLI_INT32);
    PLI_INT32 resetValue = va_arg(arguments, PLI_INT32);
    PLI_INT32 diagnostics = va_arg(arguments, PLI_INT32);
    (void)diagnostics;
#if defined(__EMSCRIPTEN__)
    (void)stopValue;
    (void)resetValue;
    setError(state, "VPI reset is not available on this platform");
    break;
#else
    if (state->resetStarting || state->pendingReset) {
      setError(state, "VPI reset is already in progress");
      break;
    }
    state->pendingReset = VPIState::PendingReset{
        resetValue, stopValue == 0, state->callbackDepth != 0};
    refreshCallbackIngress(state);
    result = 1;
    // From an imported task or function, the termination latch ends the
    // calling process once the call returns (20.2), and the scheduler then
    // resets instead of running final procedures. Final procedures and
    // cbEndOfSimulation are already past the latch, so a reset requested from
    // there (or before the simulation starts) runs now.
    if (state->pendingReset->fromCallback)
      break;
    if (state->phase == VPIPhase::Running &&
        !state->context->schedulerRunningFinals &&
        talos_rt_v1_scheduler_finish(state->context, 0) == TALOS_RT_OK)
      break;
    performPendingReset(state);
    result = 0;
    break;
#endif
  }
  case vpiSetInteractiveScope: {
    // IEEE 1800-2023 38.4: the interactive scope changes at once to a scope
    // (37.12) with a hierarchical name, the one $scope (D.11) sets and
    // $showscopes and $showvars (D.12, D.13) list.
    vpiHandle scope = va_arg(arguments, vpiHandle);
    __vpiHandle *handle = scope ? validate(scope) : nullptr;
    PLI_INT32 type = handle ? vpi_get(vpiType, scope) : 0;
    bool isScope = false;
    switch (type) {
    case vpiModule:
    case vpiInterface:
    case vpiProgram:
    case vpiPackage:
    case vpiTask:
    case vpiFunction:
    case vpiNamedBegin:
    case vpiNamedFork:
    case vpiGenScope:
    case vpiClockingBlock:
    case vpiClassDefn:
      isScope = true;
      break;
    default:
      // An unnamed begin, fork, for or foreach may be a scope too (37.12
      // details 1-2), but has no hierarchical name for $showscopes to use.
      break;
    }
    const char *name = isScope ? vpi_get_str(vpiFullName, scope) : nullptr;
    if (!name) {
      setError(state, "VPI interactive scope must be a named scope handle");
      break;
    }
    TALOS_RT_TRY {
      ContextMutexLock lock(state->context);
      state->context->interactiveScope = name;
      result = 1;
    }
    TALOS_RT_CATCH_ALL {
      setError(state, "VPI interactive scope is out of memory", vpiSystem);
      break;
    }
    // obj is the application's own handle. A change made from such a callback
    // delivers none.
    if (state->scopeChangeCallbacks != 0 && !state->deliveringScopeChange) {
      state->deliveringScopeChange = true;
      (void)dispatchOutsideCall(state, cbInteractiveScopeChange, scope);
      state->deliveringScopeChange = false;
    }
    break;
  }
  default:
    setError(state, "VPI control operation is not supported");
    break;
  }
  va_end(arguments);
  return result;
}
