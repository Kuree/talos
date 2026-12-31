//===- VPICallbacks.cpp - Callback registration and dispatch --------------===//
//
// Callback registration, lifecycle/time/sync/error dispatch, signals, and
// value-change callbacks with change capture.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "SlotConvergence.h"
#include "VPIGateDelays.h"
#include "VPIHandleToken.h"
#include "talos/Runtime/StableHandle.h"

#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <exception>
#include <new>

using namespace talos::runtime::vpi;

namespace {

vpiHandle registerValueChangeCallback(VPIState *state, p_cb_data data);
PLI_INT32 removeValueChangeCallback(VPIState *state, __vpiHandle *handle);
vpiHandle valueChangeObject(VPIState *state, VPIValueChangeBinding &binding);

/// Whether a first native watch can begin from the running call: its writers
/// publish from their next activation (talos_rt_observe_writers_unlocked), so
/// every generated activation that is running then must be one the runtime
/// holds, which publishes each change itself. That is the caller's
/// activation when the call comes from a callback the runtime dispatches or
/// from an activation it executes (runtimeHoldsActivation), whatever the
/// caller (a calltf, a context import, a callback nested in either), and no
/// application routine that generated code called from an activation the
/// runtime does not hold waits beneath (UnheldApplicationCall). Updates staged
/// before the watch still commit unpublished: see VPIState::watchHandoffRoots.
bool watchCanBeginUnlocked(const talos_rt_context *context) {
  return context->vpiUnheldCallers == 0 &&
         (context->vpiTimeCallbackActive || runtimeHoldsActivation(context));
}

/// IEEE 1800-2023 38.36.3 action reasons delivered when an error occurs.
bool isErrorActionReason(PLI_INT32 reason) {
  return reason == cbError || reason == cbPLIError;
}

/// IEEE 1800-2023 38.36.3 feature reasons. Reset callbacks bracket $reset (the
/// executable runs again: cbStartOfReset before, cbEndOfReset in the new run);
/// interactive callbacks bracket $stop, which ends a batch simulation, and a
/// $reset with a zero stop_value; cbInteractiveScopeChange follows $scope and
/// vpi_control(vpiSetInteractiveScope). Without $save/$restart, the save and
/// restart callbacks are accepted and never occur; cbUnresolvedSystf occurs
/// at the end of compile for each user-defined system task the source calls
/// and no startup routine registered. Deviation: since $reset runs the
/// executable again, the new run has only the callbacks its startup routines
/// register, and application state starts over too.
bool isFeatureReason(PLI_INT32 reason) {
  switch (reason) {
  case cbStartOfSave:
  case cbEndOfSave:
  case cbStartOfRestart:
  case cbEndOfRestart:
  case cbStartOfReset:
  case cbEndOfReset:
  case cbEnterInteractive:
  case cbExitInteractive:
  case cbInteractiveScopeChange:
  case cbUnresolvedSystf:
    return true;
  default:
    return false;
  }
}

/// Keeps the per-reason counts that let cold runtime hooks skip work when no
/// callback of their reason is registered.
void noteCountedCallback(VPIState *state, PLI_INT32 reason, bool added) {
  uint32_t *count = reason == cbError      ? &state->runTimeErrorCallbacks
                    : reason == cbPLIError ? &state->pliErrorCallbacks
                    : reason == cbInteractiveScopeChange
                        ? &state->scopeChangeCallbacks
                        : nullptr;
  if (count && (added || *count != 0))
    *count = added ? *count + 1 : *count - 1;
}

} // namespace

#if TALOS_RT_VPI_SIGNALS

namespace {

// Signals that arrived for cbSignal callbacks, bit `signal - 1` per signal.
// The handler only sets bits, which is async-signal-safe for a lock-free atomic;
// the callbacks run later on the simulation thread at the start of the next
// time slot the scheduler processes (38.36.3: "proceed to a safe point (if
// possible)"); a native clock loop hands control back for them
// (talos_rt_v1_scheduler_handoff_pending), and the end of the simulation is
// the last such point. A zero-delay loop that never ends its slot never
// reaches one.
std::atomic<uint64_t> pendingVPISignals{0};
static_assert(std::atomic<uint64_t>::is_always_lock_free);
// Signal actions are per process: one VPI state at a time may watch them.
std::atomic<VPIState *> signalOwner{nullptr};

constexpr uint64_t signalBit(int signal) { return uint64_t{1} << (signal - 1); }

} // namespace

extern "C" void vpi::talosVPISignalHandler(int signal) {
  if (signal >= 1 && signal <= 64)
    pendingVPISignals.fetch_or(signalBit(signal), std::memory_order_relaxed);
}

#endif

namespace {

void refreshTimeCallbackDeadline(VPIState *state) {
  state->context->nextVPITimeCallback =
      state->timeCallbacks.empty()
          ? std::nullopt
          : std::optional<uint64_t>(std::get<0>(*state->timeCallbacks.begin()));
#if TALOS_RT_VPI_SIGNALS
  // Signals still to deliver keep the current slot's dispatch due.
  if (state->eventCallbackDemand &&
      (state->valueChanges.pendingCount() ||
       pendingVPISignals.load(std::memory_order_relaxed) != 0))
    state->context->nextVPITimeCallback = state->context->schedulerTime;
#else
  if (state->eventCallbackDemand)
    state->context->nextVPITimeCallback = state->context->schedulerTime;
#endif
}

} // namespace

#if TALOS_RT_VPI_SIGNALS

namespace {

/// Installs the handler for the first cbSignal callback on a signal.
bool watchSignal(VPIState *state, int signal) {
  VPIState::SignalWatch &watch = state->signalWatches[signal];
  if (watch.callbacks == 0) {
    VPIState *owner = nullptr;
    if (state->watchedSignals == 0 &&
        !signalOwner.compare_exchange_strong(owner, state))
      return false;
    struct sigaction action {};
    action.sa_handler = talosVPISignalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    if (sigaction(signal, &action, &watch.previous) != 0) {
      if (state->watchedSignals == 0)
        signalOwner.store(nullptr);
      return false;
    }
    if (state->watchedSignals++ == 0) {
      ContextMutexLock lock(state->context);
      state->context->preponedSlotHooks |= kVPISignalSlotHook;
      refreshHandoffHook(state->context);
    }
  }
  ++watch.callbacks;
  refreshCallbackIngress(state);
  return true;
}

} // namespace

/// Restores the signal's earlier action once its last callback goes.
void vpi::unwatchSignal(VPIState *state, int signal) {
  if (signal < 1 || signal > 64)
    return;
  VPIState::SignalWatch &watch = state->signalWatches[signal];
  if (watch.callbacks == 0 || --watch.callbacks != 0)
    return;
  (void)sigaction(signal, &watch.previous, nullptr);
  pendingVPISignals.fetch_and(~signalBit(signal), std::memory_order_relaxed);
  if (--state->watchedSignals == 0) {
    {
      ContextMutexLock lock(state->context);
      state->context->preponedSlotHooks &= ~kVPISignalSlotHook;
      refreshHandoffHook(state->context);
    }
    signalOwner.store(nullptr);
  }
  refreshCallbackIngress(state);
}

/// Delivers the cbSignal callbacks of the signals that arrived (38.36.3), in
/// signal order and then registration order. Callbacks registered during the
/// delivery wait for a later one. A callback that ends the simulation does not
/// end the delivery: the signals already taken have no later safe point.
talos_rt_status vpi::deliverPendingSignals(VPIState *state) {
  talos_rt_context *context = state->context;
  if (!state->eventCallbackDemand)
    return TALOS_RT_OK;
  if (state->valueChanges.pendingCount() && !deliverValueChanges(state, true))
    return context->schedulerStatus;
  if (state->watchedSignals == 0 ||
      pendingVPISignals.load(std::memory_order_relaxed) == 0)
    return TALOS_RT_OK;
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state->callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  uint64_t signals = pendingVPISignals.exchange(0, std::memory_order_acq_rel);
  refreshTimeCallbackDeadline(state);
  for (int signal = 1; signal <= 64; ++signal) {
    if ((signals & signalBit(signal)) == 0)
      continue;
    for (uint64_t id : scheduled) {
      auto found = state->callbacks.find(id);
      if (found == state->callbacks.end() ||
          found->second.reason != cbSignal || found->second.index != signal)
        continue;
      s_cb_data invocation{};
      invocation.reason = cbSignal;
      invocation.cb_rtn = found->second.routine;
      invocation.user_data = found->second.userData;
      invocation.index = signal;
      ++state->callbackDepth;
      context->vpiTimeCallbackActive = true;
      talos_rt_status status = TALOS_RT_OK;
      {
        ManagedRunHoldPause pause;
        ApplicationCallback running(state);
        TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
        TALOS_RT_CATCH_ALL {
          setError(state, "VPI callback raised an exception", vpiInternal);
          status = TALOS_RT_FATAL;
        }
      }
      context->vpiTimeCallbackActive = false;
      runPendingReset(state);
      --state->callbackDepth;
      if (status != TALOS_RT_OK || context->destroyPending)
        return status;
    }
  }
  return TALOS_RT_OK;
}

#endif

namespace {

/// IEEE 1800-2023 4.10 Table 4-1: cbNBASynch runs in Pre-NBA, cbReadWriteSynch
/// in "Pre-NBA or Post-NBA", cbAtEndOfSimTime in Pre-Postponed and
/// cbReadOnlySynch in Postponed. 38.36.2 leaves the choice open for
/// cbReadWriteSynch ("This time may be before or after nonblocking assignment
/// events have been processed"). It runs in Post-NBA here, "after the events
/// in the NBA region are evaluated" (4.4.3.4), which 4.5 reaches only once
/// Active, Inactive, Pre-NBA and NBA are all empty: the design has settled
/// for this pass, as cocotb's ReadWrite trigger expects ("all HDL will have
/// executed for the time step"). A ReadWrite callback that writes therefore
/// wins over the nonblocking assignments the design performed in the pass.
std::optional<uint32_t> syncCallbackStage(PLI_INT32 reason) {
  switch (reason) {
  case cbNBASynch:
    return TALOS_RT_VPI_SYNC_PRE_NBA;
  case cbReadWriteSynch:
    return TALOS_RT_VPI_SYNC_POST_NBA;
  case cbAtEndOfSimTime:
    return TALOS_RT_VPI_SYNC_END_TIME;
  case cbReadOnlySynch:
    return TALOS_RT_VPI_SYNC_READ_ONLY;
  default:
    return std::nullopt;
  }
}

/// Whether a put scheduled with a delay mode is due by `now`.
bool scheduledPutDue(const VPIState *state, uint64_t now) {
  return !state->scheduledPutQueue.empty() &&
         state->scheduledPutQueue.begin()->first <= now;
}

} // namespace

void vpi::releaseObservationDemand(VPIState *state, PLI_INT32 reason) {
  if (!state || !observesRunningState(state, reason) ||
      state->runtimeObserverCallbacks == 0)
    return;
  if (--state->runtimeObserverCallbacks != 0)
    return;
  ContextMutexLock lock(state->context);
  talos_rt_aot_observation_demand_changed_unlocked(state->context, false);
}

/// Runs the reset vpi_control(vpiReset) requested (IEEE 1800-2023 38.4). On
/// success the executable runs again and this does not return.
void vpi::performPendingReset(VPIState *state) noexcept {
  VPIState::PendingReset reset = *state->pendingReset;
  state->pendingReset.reset();
  refreshCallbackIngress(state);
  TALOS_RT_TRY {
    (void)talos_rt_reset_to_time_zero(
        state->context, std::to_string(reset.value), reset.interactive);
  }
  TALOS_RT_CATCH_ALL {}
  // Only an executable that cannot run again gets here: the run carries on
  // or ends with a run-time error (20.10), not as if it had finished.
  setError(state, "VPI reset could not restart the simulation");
  std::fputs("error: vpi_control(vpiReset) could not restart the simulation\n",
             stderr);
  (void)talos_rt_v1_scheduler_error(state->context);
}

talos_rt_status vpi::dispatchLifecycle(VPIState *state, PLI_INT32 reason,
                                       vpiHandle object) {
  // A fixed frontier makes registration from a callback eligible only for a
  // later event. Each record is looked up again immediately before invocation
  // so removing a callback that has not run yet suppresses it safely.
  std::vector<uint64_t> scheduled;
  TALOS_RT_TRY { scheduled = state->callbackOrder; }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  if (reason == cbEndOfSimulation && state->verifySharedPuts)
    state->verifySharedPuts(state);
  talos_rt_status status = TALOS_RT_OK;
  ++state->callbackDepth;
  for (uint64_t id : scheduled) {
    auto found = state->callbacks.find(id);
    if (found == state->callbacks.end() || found->second.reason != reason)
      continue;
    auto routine = found->second.routine;
    auto *userData = found->second.userData;
    s_cb_data invocation{};
    invocation.reason = reason;
    invocation.cb_rtn = routine;
    invocation.obj = object;
    invocation.user_data = userData;
    ManagedRunHoldPause pause;
    {
      ApplicationCallback running(state);
      TALOS_RT_TRY { (void)routine(&invocation); }
      TALOS_RT_CATCH_ALL {
        setError(state, "VPI callback raised an exception", vpiInternal);
        status = TALOS_RT_FATAL;
      }
    }
    runPendingReset(state);
  }
  --state->callbackDepth;
  return status;
}

/// Delivers feature callbacks (38.36.3) as if no application VPI call were
/// active, also when an application's vpi_control causes them: their own VPI
/// calls report their own errors (and deliver cbPLIError when they fail), and
/// the error status of the call in progress is the same afterwards.
talos_rt_status vpi::dispatchOutsideCall(VPIState *state, PLI_INT32 reason,
                                         vpiHandle object) noexcept {
  const uint32_t depth = state->callDepth;
  const int level = state->errorLevel;
  std::string message;
  std::string code;
  TALOS_RT_TRY {
    message = state->errorMessage;
    code = state->errorCode;
  }
  TALOS_RT_CATCH_ALL {}
  state->callDepth = 0;
  talos_rt_status status = dispatchLifecycle(state, reason, object);
  state->callDepth = depth;
  state->errorLevel = level;
  state->errorMessage = std::move(message);
  state->errorCode = std::move(code);
  return status;
}

/// Delivers the cbError or cbPLIError callbacks registered before delivery
/// starts. Each sees the error through vpi_chk_error (restored before every
/// callback, since a callback's own VPI calls reset it), and the error stays
/// current afterwards for the application that made the failing call.
void vpi::deliverErrorCallbacks(VPIState *state, PLI_INT32 reason) noexcept {
  struct Delivery {
    VPIState *state;
    explicit Delivery(VPIState *state) : state(state) {
      state->deliveringErrorCallbacks = true;
      ++state->callbackDepth;
    }
    ~Delivery() {
      --state->callbackDepth;
      state->deliveringErrorCallbacks = false;
    }
  };
  TALOS_RT_TRY {
    std::vector<uint64_t> scheduled = state->callbackOrder;
    const std::string message = state->errorMessage;
    const std::string code = state->errorCode;
    const int level = state->errorLevel;
    Delivery delivery(state);
    for (uint64_t id : scheduled) {
      auto found = state->callbacks.find(id);
      if (found == state->callbacks.end() || found->second.reason != reason)
        continue;
      state->errorMessage = message;
      state->errorCode = code;
      state->errorLevel = level;
      s_cb_data invocation{};
      invocation.reason = reason;
      invocation.cb_rtn = found->second.routine;
      invocation.user_data = found->second.userData;
      ManagedRunHoldPause pause;
      {
        ApplicationCallback running(state);
        TALOS_RT_TRY { (void)invocation.cb_rtn(&invocation); }
        TALOS_RT_CATCH_ALL {}
      }
      runPendingReset(state);
    }
    state->errorMessage = message;
    state->errorCode = code;
    state->errorLevel = level;
  }
  TALOS_RT_CATCH_ALL {}
}

namespace {

void eraseCallback(VPIState *state, uint64_t id) {
  auto found = state->callbacks.find(id);
  if (found == state->callbacks.end())
    return;
  const PLI_INT32 reason = found->second.reason;
#if TALOS_RT_VPI_SIGNALS
  if (reason == cbSignal)
    unwatchSignal(state, found->second.index);
#endif
  if (reason == cbNextSimTime || reason == cbAtStartOfSimTime ||
      reason == cbAfterDelay) {
    if (reason == cbNextSimTime) {
      state->nextTimeCallbacks.erase({found->second.dueTime, id});
      if (state->nextTimeCallbacks.empty())
        state->context->preponedSlotHooks &= ~kVPINextTimeSlotHook;
    }
    state->timeCallbacks.erase(
        {found->second.dueTime, reason == cbAfterDelay, id});
    refreshTimeCallbackDeadline(state);
  } else if (std::optional<uint32_t> stage = syncCallbackStage(reason)) {
    state->syncCallbacks.erase({found->second.dueTime, *stage, id});
    refreshSyncCallbackDeadline(state);
  }
  // Release only this registration's tokens. Clients can keep arbitrarily
  // many unrelated signal handles across recurring time callbacks.
  for (uintptr_t alias : found->second.aliasTokens)
    state->handles.recycleCallback(alias);
  if (found->second.primaryToken)
    state->handles.recycleCallback(found->second.primaryToken);
  if (found->second.ownsObservationDemand)
    releaseObservationDemand(state, reason);
  state->callbacks.erase(found);
  auto order = std::lower_bound(state->callbackOrder.begin(),
                                state->callbackOrder.end(), id);
  if (order != state->callbackOrder.end() && *order == id)
    state->callbackOrder.erase(order);
  noteCountedCallback(state, reason, false);
}

PLI_INT32 removeCallbackHandle(VPIState *state, __vpiHandle *handle) {
  if (!state || !handle || handle->owner != state ||
      handle->kind != VPIHandleKind::Callback) {
    setError(state, "invalid VPI callback handle");
    return 0;
  }
  if (handle->form == VPIObjectForm::ValueChangeCallback)
    return removeValueChangeCallback(state, handle);
  if (state->callbacks.find(handle->cursor.offset) == state->callbacks.end()) {
    setError(state, "VPI callback was already removed");
    return 0;
  }
  eraseCallback(state, handle->cursor.offset);
  return 1;
}

} // namespace

// IEEE 1800-2023 38.36.2: a next-time subscription follows the calendar.
// Stage it for Pre-Active dispatch after the new slot's Preponed sample.
talos_rt_status
talos_rt_vpi_enter_time_slot_unlocked(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState())
    return TALOS_RT_INVALID_LIFECYCLE;
  TALOS_RT_TRY {
    auto &waiting = state->nextTimeCallbacks;
    while (!waiting.empty() &&
           waiting.begin()->first < context->schedulerTime) {
      uint64_t id = waiting.begin()->second;
      state->timeCallbacks.emplace(context->schedulerTime, false, id);
      state->callbacks.at(id).dueTime = context->schedulerTime;
      waiting.erase(waiting.begin());
    }
    if (waiting.empty())
      context->preponedSlotHooks &= ~kVPINextTimeSlotHook;
    refreshTimeCallbackDeadline(state);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

static talos_rt_status invokeTimeCallback(VPIState *state,
                                          const VPICallback &callback) {
  talos_rt_context *context = state->context;
  s_vpi_time time{};
  time.type = callback.time.type;
  if (time.type == vpiSimTime) {
    time.high = static_cast<PLI_UINT32>(context->schedulerTime >> 32);
    time.low = static_cast<PLI_UINT32>(context->schedulerTime);
  } else {
    time.real =
        static_cast<double>(context->schedulerTime / callback.ticksPerUnit);
  }
  s_cb_data invocation{};
  invocation.reason = callback.reason;
  invocation.cb_rtn = callback.routine;
  invocation.user_data = callback.userData;
  invocation.time = &time;
  if (state->verifySharedPuts)
    state->verifySharedPuts(state);
  ++state->callbackDepth;
  context->vpiTimeCallbackActive = true;
  state->activeTimeReason = callback.reason;
  talos_rt_status status = TALOS_RT_OK;
  ManagedRunHoldPause pause;
  {
    ApplicationCallback running(state);
    TALOS_RT_TRY { (void)callback.routine(&invocation); }
    TALOS_RT_CATCH_ALL {
      setError(state, "VPI callback raised an exception", vpiInternal);
      status = TALOS_RT_FATAL;
    }
  }
  state->activeTimeReason = 0;
  context->vpiTimeCallbackActive = false;
  runPendingReset(state);
  --state->callbackDepth;
  return status;
}

talos_rt_status
talos_rt_vpi_dispatch_time_callbacks_unlocked(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState() || context->vpiTimeCallbackActive)
    return TALOS_RT_INVALID_LIFECYCLE;
#if TALOS_RT_VPI_SIGNALS
  // IEEE 1800-2023 38.36.3: the callbacks of signals that arrived run at this
  // safe point, ahead of timers.
  if (talos_rt_status status = deliverPendingSignals(state);
      status != TALOS_RT_OK || context->destroyPending ||
      context->schedulerFinishRequested.load(std::memory_order_relaxed))
    return status;
#else
  if (state->eventCallbackDemand && !deliverValueChanges(state, true))
    return context->schedulerStatus;
#endif
  // IEEE 1800-2023 38.36.2: cbAfterDelay runs before execution events at
  // the selected time. This is boundary work owned by the common driver,
  // including timers registered by another timer and canceled peers.
  while (!state->timeCallbacks.empty() &&
         std::get<0>(*state->timeCallbacks.begin()) <= context->schedulerTime) {
    if (context->schedulerSlotProgress == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    ++context->schedulerSlotProgress;
    uint64_t id = std::get<2>(*state->timeCallbacks.begin());
    VPICallback callback = state->callbacks.at(id);
    if (countsSlotRuns(context))
      if (talos_rt_status status = talos_rt_count_callback_run_unlocked(
              context, callback.reason == cbAtStartOfSimTime
                           ? "cbAtStartOfSimTime"
                       : callback.reason == cbNextSimTime ? "cbNextSimTime"
                                                          : "cbAfterDelay");
          status != TALOS_RT_OK)
        return status;
    state->timeCallbacks.erase(state->timeCallbacks.begin());
    refreshTimeCallbackDeadline(state);
    talos_rt_status status = invokeTimeCallback(state, callback);
    // The callback may remove itself, release its handle, or cancel a peer.
    eraseCallback(state, id);
    if (status != TALOS_RT_OK || context->destroyPending ||
        context->schedulerFinishRequested.load(std::memory_order_relaxed))
      return status;
  }
  return TALOS_RT_OK;
}

bool talos_rt_vpi_sync_due_unlocked(talos_rt_context *context, uint32_t stage) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState())
    return false;
  const uint64_t now = context->schedulerTime;
  if (stage == TALOS_RT_VPI_SYNC_PRE_NBA && scheduledPutDue(state, now))
    return true;
  const auto &callbacks = state->syncCallbacks;
  if (callbacks.empty() || std::get<0>(*callbacks.begin()) > now)
    return false;
  // Every due callback is normally due now: find its stage directly rather
  // than walking the earlier stages' callbacks.
  if (std::get<0>(*callbacks.begin()) == now) {
    auto stageDue = [&](uint32_t wanted) {
      // The first callback at this time also has the lowest stage key.
      // In particular one read-only callback settles every stage query.
      const uint32_t first = std::get<1>(*callbacks.begin());
      if (first >= wanted || callbacks.size() == 1)
        return first == wanted;
      auto entry = callbacks.lower_bound({now, wanted, 0});
      return entry != callbacks.end() && std::get<0>(*entry) == now &&
             std::get<1>(*entry) == wanted;
    };
    return stageDue(stage) || (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
                               stageDue(TALOS_RT_VPI_SYNC_END_TIME));
  }
  for (const auto &[dueTime, entryStage, id] : callbacks) {
    if (dueTime > now)
      return false;
    if (entryStage == stage || (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
                                entryStage == TALOS_RT_VPI_SYNC_END_TIME))
      return true;
  }
  return false;
}

talos_rt_status
talos_rt_vpi_dispatch_sync_callbacks_unlocked(talos_rt_context *context,
                                              uint32_t stage) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState() || context->vpiTimeCallbackActive)
    return TALOS_RT_INVALID_LIFECYCLE;
  // IEEE 1800-2023 38.36.2: each synchronization callback runs once, at its
  // region of the selected time. Snapshot the due set: a callback registered
  // by one of them for this time waits for the next pass over the region.
  // Pre-Postponed callbacks can schedule more work. Return to region
  // arbitration before any Postponed read-only callback observes the slot.
  if (stage == TALOS_RT_VPI_SYNC_READ_ONLY &&
      talos_rt_vpi_sync_due_unlocked(context, TALOS_RT_VPI_SYNC_END_TIME))
    stage = TALOS_RT_VPI_SYNC_END_TIME;
  std::vector<uint64_t> due;
  TALOS_RT_TRY {
    for (const auto &[dueTime, entryStage, id] : state->syncCallbacks) {
      if (dueTime > context->schedulerTime)
        break;
      if (entryStage == stage)
        due.push_back(id);
    }
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not snapshot VPI callbacks", vpiSystem);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  // Scheduled puts land where the Pre-NBA callbacks (cbNBASynch) run, in
  // the order they were scheduled and the callbacks registered: the puts
  // scheduled before the oldest due callback land now, or else the callbacks
  // registered before the oldest due put run. Either way the scheduler runs
  // the Active work they caused before it comes back here (4.5), so a
  // callback that registers itself again for this time slot cannot starve a
  // put. Post-NBA callbacks (cbReadWriteSynch) run only once Pre-NBA and the
  // NBA region are empty, so every due put lands before them.
  uint64_t firstPut = std::numeric_limits<uint64_t>::max();
  if (stage == TALOS_RT_VPI_SYNC_PRE_NBA &&
      scheduledPutDue(state, context->schedulerTime)) {
    const uint64_t firstCallback =
        due.empty() ? std::numeric_limits<uint64_t>::max()
                    : *std::min_element(due.begin(), due.end());
    firstPut = state->scheduledPutQueue.begin()->second;
    if (firstPut < firstCallback)
      return state->landScheduledPuts(state, firstCallback);
  }
  const char *reason =
      stage == TALOS_RT_VPI_SYNC_PRE_NBA    ? "cbNBASynch"
      : stage == TALOS_RT_VPI_SYNC_POST_NBA ? "cbReadWriteSynch"
      : stage == TALOS_RT_VPI_SYNC_END_TIME ? "cbAtEndOfSimTime"
                                            : "cbReadOnlySynch";
  for (uint64_t id : due) {
    if (id > firstPut)
      break;
    auto found = state->callbacks.find(id);
    if (found == state->callbacks.end())
      continue;
    if (countsSlotRuns(context))
      if (talos_rt_status status =
              talos_rt_count_callback_run_unlocked(context, reason);
          status != TALOS_RT_OK)
        return status;
    VPICallback callback = found->second;
    talos_rt_status status = invokeTimeCallback(state, callback);
    eraseCallback(state, id);
    if (status != TALOS_RT_OK || context->destroyPending ||
        context->schedulerFinishRequested.load(std::memory_order_relaxed))
      return status;
  }
  return TALOS_RT_OK;
}

static vpiHandle registerCallback(VPIState *state, p_cb_data callbackData);

extern "C" TALOS_VPI_EXPORT vpiHandle vpi_register_cb(p_cb_data callbackData) {
  VPICallScope vpiCallScope;
  VPIState *state = currentState();
  if (!state || !callbackData || !callbackData->cb_rtn) {
    setError(state, "VPI callback registration requires data and a routine");
    return nullptr;
  }
  vpiHandle handle = registerCallback(state, callbackData);
  // The routine of an admitted registration may run while generated writers
  // run, unless it runs only before or after the simulation run, or at
  // elaboration (IEEE 1800-2023 38.36.3).
  if (handle && !isLifecycleReason(callbackData->reason) &&
      callbackData->reason != cbUnresolvedSystf) {
    ContextMutexLock lock(state->context);
    talos_rt_vpi_applications_may_run_unlocked(state->context);
  }
  return handle;
}

static vpiHandle registerCallback(VPIState *state, p_cb_data callbackData) {
  const std::optional<uint32_t> sync = syncCallbackStage(callbackData->reason);
  const bool nextTime = callbackData->reason == cbNextSimTime;
  const bool startTime = callbackData->reason == cbAtStartOfSimTime;
  const bool timer =
      callbackData->reason == cbAfterDelay || startTime || nextTime || sync;
  const bool signal = callbackData->reason == cbSignal;
  if (!isLifecycleReason(callbackData->reason) &&
      !isErrorActionReason(callbackData->reason) &&
      !isFeatureReason(callbackData->reason) && !timer && !signal) {
    if (callbackData->reason == cbValueChange)
      return registerValueChangeCallback(state, callbackData);
    if (state->phase == VPIPhase::StartupRestricted)
      state->unsupportedStartup = true;
    setError(state, "VPI callback reason is not implemented");
    return nullptr;
  }
  ContextMutexLock lock(state->context);
  VPICallback callback{};
  callback.reason = callbackData->reason;
  callback.routine = callbackData->cb_rtn;
  callback.userData = callbackData->user_data;
  if (timer) {
    if (state->phase == VPIPhase::EndSimulation ||
        state->phase == VPIPhase::Ended) {
      setError(state, "VPI timer cannot be registered after simulation ends");
      return nullptr;
    }
    // IEEE 1800-2023 38.36.2 requires an explicit time format; copy it
    // before returning so stack registration records never escape.
    if (!callbackData->time ||
        (callbackData->time->type != vpiSimTime &&
         callbackData->time->type != vpiScaledRealTime)) {
      setError(state, "VPI timer requires simulation or scaled real time");
      return nullptr;
    }
    callback.time = *callbackData->time;
    uint64_t delay = 0;
    if (callback.time.type == vpiSimTime) {
      if (!nextTime)
        delay = (uint64_t{callback.time.high} << 32) | callback.time.low;
    } else {
      int32_t precision = 0;
      if (!globalTimeExponent(state, precision))
        return nullptr;
      int32_t unit = precision;
      if (callbackData->obj) {
        __vpiHandle *object = validate(callbackData->obj);
        if (!object)
          return nullptr;
        auto scope = timeScopeFor(object);
        if (!scope) {
          setError(state, "VPI timer object timescale is unavailable");
          return nullptr;
        }
        unit = scope->timeUnit;
      }
      callback.ticksPerUnit =
          std::pow(10.0L, static_cast<long double>(unit) - precision);
      long double ticks =
          nextTime ? 0 : std::round(callback.time.real * callback.ticksPerUnit);
      // Comparing against 2^64 avoids an overflowing conversion on targets
      // where long double has only double precision (including wasm32).
      if (!std::isfinite(ticks) || (!nextTime && callback.time.real < 0) ||
          ticks < 0 || ticks >= std::ldexp(1.0L, 64)) {
        setError(state, "VPI timer delay is outside simulation time range");
        return nullptr;
      }
      delay = static_cast<uint64_t>(ticks);
    }
    if (delay > UINT64_MAX - state->context->schedulerTime) {
      setError(state, "VPI timer deadline overflows simulation time");
      return nullptr;
    }
    if (!delay && startTime && state->phase == VPIPhase::Running &&
        state->activeTimeReason != cbAtStartOfSimTime) {
      setError(state, "current time slot has already started");
      return nullptr;
    }
    if (!delay && state->activeTimeReason == cbReadOnlySynch &&
        (callbackData->reason == cbReadWriteSynch ||
         callbackData->reason == cbAtEndOfSimTime ||
         callbackData->reason == cbNBASynch ||
         callbackData->reason == cbAfterDelay)) {
      setError(
          state,
          "cannot schedule earlier regions from read-only synchronization");
      return nullptr;
    }
    callback.dueTime = state->context->schedulerTime + delay;
  }
  if (signal) {
#if TALOS_RT_VPI_SIGNALS
    // 38.36.3: "set the index field to one of the legal signals specified by
    // the operating system"; one a handler can catch.
    // A fault signal (a bad access, an illegal instruction, a trap) would
    // run the faulting instruction again after a handler that only records
    // it, so those keep their own action.
    const PLI_INT32 number = callbackData->index;
    if (number < 1 || number > 64 || number == SIGKILL || number == SIGSTOP ||
        number == SIGSEGV || number == SIGBUS || number == SIGFPE ||
        number == SIGILL || number == SIGTRAP || number == SIGSYS) {
      setError(state, "VPI signal callback needs a signal a handler can catch "
                      "and return from");
      return nullptr;
    }
    callback.index = number;
#else
    setError(state, "VPI signal callbacks are not available on this platform");
    return nullptr;
#endif
  }
  // Lifecycle callbacks ignore obj, time, value and index (38.36.3).
  // A signal watch the record does not hold yet is undone on failure.
  bool unheldWatch = false;
  TALOS_RT_TRY {
    if (state->nextCallbackId == std::numeric_limits<uint64_t>::max()) {
      setError(state, "VPI callback identifier space is exhausted", vpiSystem);
      return nullptr;
    }
    const uint64_t id = state->nextCallbackId++;
    callback.id = id;
#if TALOS_RT_VPI_SIGNALS
    // Watched with the record, so every eraseCallback has a match.
    if (signal) {
      if (!watchSignal(state, callback.index)) {
        setError(state,
                 signalOwner.load() != state && signalOwner.load()
                     ? "VPI signals are watched by another simulation"
                     : "VPI signal handler could not be installed",
                 vpiSystem);
        return nullptr;
      }
      unheldWatch = true;
    }
#endif
    auto inserted = state->callbacks.try_emplace(id, callback);
    if (!inserted.second) {
#if TALOS_RT_VPI_SIGNALS
      if (unheldWatch)
        unwatchSignal(state, callback.index);
#endif
      setError(state, "VPI callback identifier collision", vpiInternal);
      return nullptr;
    }
    unheldWatch = false;
    // Counted with the record, so every eraseCallback has a match.
    noteCountedCallback(state, callbackData->reason, true);
    TALOS_RT_TRY {
      state->callbackOrder.push_back(id);
      if (sync)
        state->syncCallbacks.emplace(callback.dueTime, *sync, id);
      else if (nextTime) {
        state->nextTimeCallbacks.emplace(callback.dueTime, id);
        state->context->preponedSlotHooks |= kVPINextTimeSlotHook;
      } else if (timer)
        state->timeCallbacks.emplace(callback.dueTime, !startTime, id);
    }
    TALOS_RT_CATCH_ALL {
      eraseCallback(state, id);
      TALOS_RT_RETHROW;
    }
    vpiHandle result = makeCallbackHandle(state, id);
    if (!result) {
      eraseCallback(state, id);
    } else {
      if (sync)
        refreshSyncCallbackDeadline(state);
      else if (timer)
        refreshTimeCallbackDeadline(state);
      // The shared loop refreshes its calendar after draining the slot.
      // Exclusive run_until holds its deadline by value. An earlier callback
      // must interrupt it even when registered in that drain (38.36.2).
      // Observation demand does not stop a running loop. A synchronization
      // point due now is checked after each step (refreshHandoffHook).
      auto *context = state->context;
      if (timer && context->nativeScheduleRunning &&
          context->nativeSchedulePlan &&
          !(context->nativeSchedulePlan->flags &
            TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC) &&
          !(sync && callback.dueTime == context->schedulerTime) &&
          callback.dueTime < context->nativePeriodicRuntimeDeadline) {
        context->postponedHooksDisarmed = true;
        // A value change callback can run inside a step of the loop. That
        // step ends the slot in this hook
        // (talos_rt_v1_scheduler_postponed_slot_aot).
        context->postponedSlotHooks |= kVPIWriterSlotHook;
      }
      acquireObservationDemand(state, callbackData->reason);
      inserted.first->second.ownsObservationDemand =
          observesRunningState(state, callbackData->reason);
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
#if TALOS_RT_VPI_SIGNALS
    if (unheldWatch)
      unwatchSignal(state, callback.index);
#endif
    setError(state, "VPI callback registry is out of memory", vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
#if TALOS_RT_VPI_SIGNALS
    if (unheldWatch)
      unwatchSignal(state, callback.index);
#endif
    setError(state, "could not register VPI callback", vpiInternal);
    return nullptr;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_INT32 vpi_remove_cb(vpiHandle opaque) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (!state)
    return 0;
  const uintptr_t token = reinterpret_cast<uintptr_t>(opaque);
  auto found = token ? state->handles.find(token) : state->handles.end();
  if (!token || found == state->handles.end()) {
    setError(state, "invalid VPI callback handle");
    return 0;
  }
  return removeCallbackHandle(state, found->second.get());
}

extern "C" TALOS_VPI_EXPORT void vpi_get_cb_info(vpiHandle opaque,
                                                 p_cb_data destination) {
  VPICallScope vpiCallScope;
  if (!destination)
    return;
  *destination = {};
  __vpiHandle *handle = validate(opaque, VPIHandleKind::Callback);
  VPICallback *callback = findCallback(handle);
  if (!callback)
    return;
  destination->reason = callback->reason;
  destination->cb_rtn = callback->routine;
  destination->user_data = callback->userData;
  if (callback->reason == cbSignal)
    destination->index = callback->index;
  if (callback->reason == cbAfterDelay || callback->reason == cbNextSimTime ||
      callback->reason == cbAtStartOfSimTime ||
      syncCallbackStage(callback->reason)) {
    handle->owner->timeScratch = callback->time;
    destination->time = &handle->owner->timeScratch;
  }
  if (handle->form == VPIObjectForm::ValueChangeCallback) {
    auto &record = *handle->owner->valueChanges.find(handle->cursor.offset);
    destination->obj = valueChangeObject(handle->owner, *record.binding);
    handle->owner->timeScratch = callback->time;
    destination->time = &handle->owner->timeScratch;
    handle->owner->callbackValueScratch = {};
    handle->owner->callbackValueScratch.format = record.requestedFormat;
    destination->value = &handle->owner->callbackValueScratch;
    destination->index = callback->index;
  }
}

extern "C" TALOS_VPI_EXPORT void
vpi_get_systf_info(vpiHandle opaque, p_vpi_systf_data destination) {
  VPICallScope vpiCallScope;
  VPIState *state = requireState();
  if (destination)
    *destination = {};
  if (!state)
    return;
  if (!destination) {
    setError(state, "VPI system task/function info destination is null");
    return;
  }
  __vpiHandle *handle = validate(opaque, VPIHandleKind::SystemTf);
  VPISystemTf *systemTf = findSystemTf(handle);
  if (!systemTf) {
    if (handle)
      setError(state, "VPI system task/function registration is unavailable",
               vpiInternal);
    return;
  }
  destination->type = systemTf->type;
  destination->sysfunctype = systemTf->sysfunctype;
  destination->tfname = reinterpret_cast<PLI_BYTE8 *>(systemTf->name.data());
  destination->calltf = systemTf->calltf;
  destination->compiletf = systemTf->compiletf;
  destination->sizetf = systemTf->sizetf;
  destination->user_data = systemTf->userData;
}

extern "C" TALOS_VPI_EXPORT vpiHandle
vpi_register_systf(p_vpi_systf_data registration) {
  VPICallScope vpiCallScope;
  VPIState *state = currentState();
  if (!state || !registration) {
    setError(state, "VPI system task/function registration requires data");
    return nullptr;
  }
  if (state->phase != VPIPhase::StartupRestricted &&
      state->phase != VPIPhase::BeforeEndCompile) {
    setError(state, "VPI system task/function registration must occur before "
                    "elaboration");
    return nullptr;
  }
  if (registration->type != vpiSysTask && registration->type != vpiSysFunc) {
    setError(state,
             "VPI system task/function type must be vpiSysTask or vpiSysFunc");
    return nullptr;
  }
  if (registration->type == vpiSysFunc &&
      !isSystemFuncType(registration->sysfunctype)) {
    setError(state, "unsupported VPI system function return type");
    return nullptr;
  }
  if (!registration->tfname || registration->tfname[0] != '$' ||
      registration->tfname[1] == '\0') {
    setError(state, "VPI system task/function name must start with '$' and be "
                    "nonempty");
    return nullptr;
  }
  if (!isSystemTfName(registration->tfname)) {
    setError(state, "VPI system task/function name is not a simple identifier");
    return nullptr;
  }

  TALOS_RT_TRY {
    if (state->nextSystemTfId == std::numeric_limits<uint64_t>::max()) {
      setError(state, "VPI system task/function identifier space is exhausted",
               vpiSystem);
      return nullptr;
    }
    const uint64_t id = state->nextSystemTfId++;
    VPISystemTf systemTf;
    systemTf.id = id;
    systemTf.type = registration->type;
    systemTf.sysfunctype =
        registration->type == vpiSysFunc ? registration->sysfunctype : 0;
    systemTf.name = registration->tfname;
    systemTf.calltf = registration->calltf;
    systemTf.compiletf = registration->compiletf;
    systemTf.sizetf =
        registration->type == vpiSysFunc ? registration->sizetf : nullptr;
    systemTf.userData = registration->user_data;
    auto inserted = state->systemTfs.try_emplace(id, std::move(systemTf));
    if (!inserted.second) {
      setError(state, "VPI system task/function identifier collision",
               vpiInternal);
      return nullptr;
    }
    TALOS_RT_TRY { state->systemTfOrder.push_back(id); }
    TALOS_RT_CATCH_ALL {
      state->systemTfs.erase(id);
      TALOS_RT_RETHROW;
    }
    vpiHandle result = makeSystemTfHandle(state, id);
    if (!result) {
      state->systemTfs.erase(id);
      state->systemTfOrder.pop_back();
    }
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "VPI system task/function registry is out of memory",
             vpiSystem);
    return nullptr;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not register VPI system task/function", vpiInternal);
    return nullptr;
  }
}

void talos_rt_vpi_signal_poll_unlocked(talos_rt_context *context) noexcept {
#if TALOS_RT_VPI_SIGNALS
  if (pendingVPISignals.load(std::memory_order_relaxed) == 0)
    return;
  if (!context->nextVPITimeCallback ||
      *context->nextVPITimeCallback > context->schedulerTime)
    context->nextVPITimeCallback = context->schedulerTime;
#else
  (void)context;
#endif
}

bool talos_rt_vpi_signals_pending() noexcept {
#if TALOS_RT_VPI_SIGNALS
  return pendingVPISignals.load(std::memory_order_relaxed) != 0;
#else
  return false;
#endif
}

extern "C" talos_rt_status
talos_rt_vpi_bind_static_change_target(talos_rt_context *context, void *object,
                                       int32_t format,
                                       VPIStaticChangeTarget *out) {
  if (out)
    *out = {};
  if (!context || !object || !out)
    return TALOS_RT_INVALID_ARGUMENT;
  auto *state = currentState();
  if (!state || state->context != context || context->vpiState != state)
    return TALOS_RT_INVALID_LIFECYCLE;
  auto *handle = findHandle(static_cast<vpiHandle>(object));
  if (!handle || handle->owner != state ||
      handle->kind != VPIHandleKind::Object)
    return TALOS_RT_INVALID_HANDLE;
  // Automatic declarations and their indexed descendants retain a frame
  // identity, even when their current value happens to fit a machine word.
  if (handle->frameActivation || handle->localDeclarationID ||
      handle->allocationScheme == vpiAutomaticScheme)
    return TALOS_RT_PERMISSION_DENIED;
  if ((handle->form != VPIObjectForm::Design &&
       handle->form != VPIObjectForm::Indexed) ||
      handle->dynamicObject || handle->logicalProcess ||
      handle->expressionFrameActivation)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (!allowProtectedSource(handle, "vpi_register_cb"))
    return TALOS_RT_PERMISSION_DENIED;
  // A ref obj changes when the object that it refers to does (IEEE 1800-2023
  // 37.15 detail 1).
  vpiHandle watched = nullptr;
  VPIExpressionInfo element{};
  if (vpiTypeForHandle(handle) == vpiRefObj)
    watched = vpi_handle(vpiActual, static_cast<vpiHandle>(object));
  else if (isElementSelection(handle, &element) &&
           (element.kind != vpiVarSelect || element.constantSelect))
    watched = selectedElement(handle, element);
  if (watched) {
    const auto status =
        talos_rt_vpi_bind_static_change_target(context, watched, format, out);
    state->handles.erase(reinterpret_cast<uintptr_t>(watched));
    return status;
  }
  talos_rt_design_info_v1 original{};
  if (!infoFor(handle, original))
    return TALOS_RT_INVALID_HANDLE;
  if (original.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
    return TALOS_RT_PERMISSION_DENIED;
  VPIExpressionInfo expression{};
  const bool staticSelect =
      isSourceSelection(handle, &expression) && expression.constantSelect;
  if (!staticSelect && original.kind != TALOS_RT_DESIGN_RECORD_STORAGE &&
      original.kind != TALOS_RT_DESIGN_RECORD_NET)
    return TALOS_RT_TIER_UNAVAILABLE;
  auto *policy = valuePolicyFor(handle);
  VPIValueSource source{};
  if (!policy || !valueSourceFor(handle, *policy, source))
    return TALOS_RT_TIER_UNAVAILABLE;
  if (source.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
    return TALOS_RT_PERMISSION_DENIED;
  if (source.primitiveValue || source.exactType == vpiClassVar ||
      !valueRequirementsSatisfied(handle, source, *policy) ||
      (source.policy != policy &&
       !valueRequirementsSatisfied(handle, source, *source.policy)))
    return TALOS_RT_TIER_UNAVAILABLE;
  int32_t closest = vpiObjTypeVal;
  if (!resolveObjectTypeValueFormat(handle, source, closest) ||
      closest == vpiStringVal)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (format == vpiObjTypeVal)
    format = closest;
  if (closest == vpiRealVal && format != vpiRealVal && format != vpiSuppressVal)
    return TALOS_RT_TIER_UNAVAILABLE;
  switch (format) {
  case vpiSuppressVal:
  case vpiBinStrVal:
  case vpiOctStrVal:
  case vpiDecStrVal:
  case vpiHexStrVal:
  case vpiScalarVal:
  case vpiIntVal:
  case vpiRealVal:
  case vpiStringVal:
  case vpiTimeVal:
  case vpiVectorVal:
    break;
  case vpiStrengthVal:
    return TALOS_RT_TIER_UNAVAILABLE;
  default:
    return TALOS_RT_INVALID_ARGUMENT;
  }
  if (format != vpiSuppressVal &&
      !talos::reflection::acceptsVPIValueFormat(*source.policy, format))
    return TALOS_RT_INVALID_ARGUMENT;
  auto backing = source.cursor;
  uint64_t selectedOffset = source.selectionBitOffset;
  // The function works on a copy of this variable (13.4.2), so a watch would
  // miss its changes.
  if (isUnstoredVariable(handle->owner, source.cursor)) {
    out->unstoredVariable = true;
    return TALOS_RT_TIER_UNAVAILABLE;
  }
  auto isExportWritten = [&](talos_rt_design_cursor_v1 cursor) {
    talos_rt_design_info_v1 info{};
    return talos_rt_cached_design_info(context, cursor, &info) == TALOS_RT_OK &&
           (info.kind == TALOS_RT_DESIGN_RECORD_STORAGE ||
            info.kind == TALOS_RT_DESIGN_RECORD_NET) &&
           (info.capabilities & TALOS_RT_DESIGN_CAP_EXPORT_WRITTEN) != 0;
  };
  if (isExportWritten(source.cursor)) {
    out->exportWritten = true;
    return TALOS_RT_TIER_UNAVAILABLE;
  }
  bool isNet = source.info.kind == TALOS_RT_DESIGN_RECORD_NET;
  if (staticSelect) {
    // A constant packed selection observes the backing value's span while
    // retaining its own callback handle and format (38.36.1, lines 74042–74048).
    VPISelectedSpan span{};
    if (selectedObjectSpan(handle, source, source.info.bit_width, false,
                           span) != TALOS_RT_OK)
      return TALOS_RT_TIER_UNAVAILABLE;
    if (span.info.capabilities & TALOS_RT_DESIGN_CAP_FRAME_LOCAL)
      return TALOS_RT_PERMISSION_DENIED;
    if (isUnstoredVariable(handle->owner, span.cursor)) {
      out->unstoredVariable = true;
      return TALOS_RT_TIER_UNAVAILABLE;
    }
    if (isExportWritten(span.cursor)) {
      out->exportWritten = true;
      return TALOS_RT_TIER_UNAVAILABLE;
    }
    backing = span.cursor;
    selectedOffset = span.offset;
    isNet = span.info.kind == TALOS_RT_DESIGN_RECORD_NET;
  }
  VPIStaticChangeTarget target;
  if (talos_rt_design_state_location(context, backing,
                                     &target.rootStateOffset, &target.rootWidth,
                                     &target.fourState) != TALOS_RT_OK)
    return TALOS_RT_TIER_UNAVAILABLE;
  if (!source.info.bit_width || selectedOffset > target.rootWidth ||
      source.info.bit_width > target.rootWidth - selectedOffset)
    return TALOS_RT_INVALID_HANDLE;
  // The publication and delivery carry root widths and offsets as 32 bits.
  if (target.rootWidth > UINT32_MAX)
    return TALOS_RT_TIER_UNAVAILABLE;
  target.object = backing;
  target.selectedOffset = target.rootStateOffset + selectedOffset;
  target.selectedWidth = source.info.bit_width;
  target.objectType = source.exactType;
  target.valueFormat = format;
  target.realPayload = closest == vpiRealVal && format == vpiRealVal;
  target.isSigned = valueSigned(handle, source);
  target.isNet = isNet;
  *out = target;
  return TALOS_RT_OK;
}

namespace {

// Read `width` (at most 64) state bits at absolute bit `offset`.
bool readValueChangeSpan(VPIState *state, uint64_t offset, uint64_t width,
                         uint64_t &value, uint64_t &unknown,
                         bool fourState = true) {
  auto *context = state->context;
  if (!context->execution || !width || width > 64 ||
      offset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - offset)
    return false;
  auto read = [&](const auto &plane, uint64_t &out) {
    const uint64_t word = offset / 64;
    const unsigned shift = offset % 64;
    if (word >= plane.size())
      return false;
    out = plane[word] >> shift;
    if (shift && width > 64 - shift) {
      if (word + 1 >= plane.size())
        return false;
      out |= plane[word + 1] << (64 - shift);
    }
    if (width != 64)
      out &= (uint64_t{1} << width) - 1;
    return true;
  };
  unknown = 0;
  return read(context->stateValue, value) &&
         (!fourState || context->twoState() ||
          read(context->stateUnknown, unknown));
}

// Read `width` (above 64) state bits at absolute bit `offset` into `value`
// and `unknown` (each (width + 63) / 64 words, bits above the width clear).
bool readWideValueChangeSpan(VPIState *state, uint64_t offset, uint64_t width,
                             uint64_t *value, uint64_t *unknown,
                             bool fourState = true) {
  auto *context = state->context;
  if (!context->execution || width <= 64 ||
      offset > context->execution->state_bit_count ||
      width > context->execution->state_bit_count - offset)
    return false;
  const size_t count = (width + 63) / 64;
  auto read = [&](const auto &plane, uint64_t *out) {
    for (size_t limb = 0; limb != count; ++limb) {
      const uint64_t bit = offset + limb * 64;
      const uint64_t word = bit / 64;
      const unsigned shift = bit % 64;
      const uint64_t bits = std::min<uint64_t>(64, width - limb * 64);
      if (word >= plane.size())
        return false;
      uint64_t part = plane[word] >> shift;
      if (shift && bits > 64 - shift) {
        if (word + 1 >= plane.size())
          return false;
        part |= plane[word + 1] << (64 - shift);
      }
      out[limb] = bits == 64 ? part : part & ((uint64_t{1} << bits) - 1);
    }
    return true;
  };
  if (!read(context->stateValue, value))
    return false;
  if (!fourState || context->twoState())
    std::fill(unknown, unknown + count, uint64_t{0});
  else if (!read(context->stateUnknown, unknown))
    return false;
  return true;
}

// The watch of the last registration is gone: forget the span.
void resetValueChangeSpan(VPIValueChangeRoot &root) {
  root.spanStart = root.spanEnd = 0;
  root.value = root.unknown = 0;
  std::vector<uint64_t>().swap(root.wide);
}

// Snapshot the current value of root bits [start, end) as the root's span.
// Bits the span already covered restart from their current value too; the
// caller captures the old span first, so the old snapshot equals it.
bool snapshotValueChangeSpan(VPIState *state, VPIValueChangeRoot &root,
                             bool fourState, uint64_t start, uint64_t end) {
  const uint64_t width = end - start;
  // Later partial publications capture the span from the runtime image.
  // Seed it before handing the writers over. An unscoped watch also marks
  // every overlapping static root dirty, taking ownership of the entire
  // root (IEEE 1800-2023 38.36.1, lrm-2023.txt:74040-74048).
  auto *context = state->context;
  const uint64_t offset = root.offset + start;
  if (const auto *plan = directStateReadPlanUnlocked(context)) {
    if (!context->nativeScopedWrite && !root.registrations)
      refreshCleanRootsFromGeneratedPlanesUnlocked(context, root.offset,
                                                   root.width, plan);
    else
      refreshCleanStateRangeUnlocked(context, plan->state_value,
                                     plan->state_unknown, offset, width);
  }

  // Binding validated the object and span under this same lock. Snapshot
  // the seeded image just as a subsequent partial publication will.
  if (width > 64) {
    const size_t count = (width + 63) / 64;
    std::vector<uint64_t> planes(4 * count, 0);
    if (!readWideValueChangeSpan(state, offset, width,
                                 planes.data() + 2 * count,
                                 planes.data() + 3 * count, fourState))
      return false;
    std::copy(planes.begin() + 2 * count, planes.end(), planes.begin());
    root.wide = std::move(planes);
  } else if (!readValueChangeSpan(state, offset, width, root.value,
                                  root.unknown, fourState)) {
    return false;
  }
  root.spanStart = start;
  root.spanEnd = end;
  return true;
}

vpiHandle valueChangeObject(VPIState *state, VPIValueChangeBinding &binding) {
  if (binding.exposedToken && state->handles.lookup(binding.exposedToken))
    return reinterpret_cast<vpiHandle>(binding.exposedToken);
  TALOS_RT_TRY {
    auto object = std::make_unique<__vpiHandle>(binding.object);
    object->changeBinding.reset();
    auto handle = keepHandle(state, std::move(object));
    binding.exposedToken = reinterpret_cast<uintptr_t>(handle);
    return handle;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not recover callback object handle", vpiSystem);
    return nullptr;
  }
}

// talos_rt_context::vpiNBAHandoffRoot: whether `staticRoot` belongs to a root
// first watched in the current time slot from code that may run beneath
// generated code (VPIState::watchHandoffRoots).
bool nbaHandoffRoot(const talos_rt_context *context, uint32_t staticRoot) {
  const auto *state = static_cast<const VPIState *>(context->vpiState);
  if (!state || state->watchHandoffTime != context->schedulerTime)
    return false;
  for (uint64_t alias : state->watchHandoffRoots) {
    auto found = state->valueChangeRoots.find(alias);
    if (found != state->valueChangeRoots.end() && found->second &&
        std::find(found->second->watchedRoots.begin(),
                  found->second->watchedRoots.end(),
                  staticRoot) != found->second->watchedRoots.end())
      return true;
  }
  return false;
}

// TALOS_RT_VERIFY_SHARED_PUTS, for tests: a word of the runtime's image that
// still differs once every word generated code may have stored was copied is a
// runtime store that never reached the generated planes. The rejoin would lose
// it.
void checkPlanesBeforeRejoin(talos_rt_context *context) {
  const uint64_t bits = context->nativeStateBitCount;
  if (!importNativeStatePlanesUnlocked(context, context->nativeStateValue,
                                       context->nativeStateUnknown, bits))
    return;
  for (uint64_t bit = 0; bit < bits; bit += 64) {
    const uint64_t count = std::min<uint64_t>(64, bits - bit);
    if (loadPackedBits(context->stateValue, bit, count) ==
            loadPackedBytes(context->nativeStateValue, bit, count) &&
        (context->twoState() ||
         loadPackedBits(context->stateUnknown, bit, count) ==
             loadPackedBytes(context->nativeStateUnknown, bit, count)))
      continue;
    std::fprintf(stderr,
                 "talos: internal error: the state images differ as they join "
                 "at time %" PRIu64 ", state bit %" PRIu64 "\n",
                 context->schedulerTime, bit);
    std::abort();
  }
}

// NativeObservedWriters::planesHoldPublished. A span that differs has a store
// that its writer has not published.
bool planesHoldPublished(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || !context->nativeStateValue ||
      (!context->nativeStateUnknown && !context->twoState()))
    return false;
  for (const auto &[alias, root] : state->valueChangeRoots) {
    if (!root || !root->registrations)
      continue;
    const uint64_t offset = root->offset + root->spanStart;
    const uint64_t width = root->spanEnd - root->spanStart;
    const uint64_t *value = &root->value, *unknown = &root->unknown;
    if (width > 64) {
      value = root->wide.data();
      unknown = value + (width + 63) / 64;
    }
    if (offset > context->nativeStateBitCount ||
        width > context->nativeStateBitCount - offset)
      return false;
    for (uint64_t bit = 0; bit < width; bit += 64) {
      const uint64_t count = std::min<uint64_t>(64, width - bit);
      if (loadPackedBytes(context->nativeStateValue, offset + bit, count) !=
              value[bit / 64] ||
          (!context->twoState() &&
           loadPackedBytes(context->nativeStateUnknown, offset + bit, count) !=
               unknown[bit / 64]))
        return false;
    }
  }
  if (state->noteSharedPuts)
    checkPlanesBeforeRejoin(context);
  return true;
}

vpiHandle registerValueChangeCallback(VPIState *state, p_cb_data data) {
  if (!requireState()) {
    if (state->phase == VPIPhase::StartupRestricted)
      state->unsupportedStartup = true;
    return nullptr;
  }
  if (state->phase == VPIPhase::EndSimulation ||
      state->phase == VPIPhase::Ended || !data->obj || !data->time ||
      !data->value ||
      (data->time->type != vpiSimTime &&
       data->time->type != vpiScaledRealTime &&
       data->time->type != vpiSuppressTime)) {
    setError(state, "a value change callback needs an object, a value format "
                    "and a time type");
    return nullptr;
  }
  ContextMutexLock lock(state->context);
  VPIStaticChangeTarget target;
  const auto status = talos_rt_vpi_bind_static_change_target(
      state->context, data->obj, data->value->format, &target);
  if (status != TALOS_RT_OK) {
    setError(
        state,
        target.unstoredVariable
            ? "value change callbacks on an argument or return variable of "
              "this function or task are not supported"
        : target.exportWritten
            ? "value change callbacks on a variable written by an exported "
              "function are not supported"
        : status == TALOS_RT_PERMISSION_DENIED
            ? "value change callbacks on automatic variables or protected "
              "code are not supported"
            : "value change callbacks are not supported for this object "
              "and value format");
    return nullptr;
  }
  const auto *execution = state->context->execution;
  // Bytecode publishes at each source store. Exports still require the
  // writer certificate, but the interpreter has no native actors to revoke
  // when a callback starts watching another variable (38.36.1).
  const bool certified =
      execution &&
      (execution->flags & TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS);
  const bool sourceRun =
      execution && (execution->flags & TALOS_RT_EXECUTION_REQUIRE_BYTECODE) &&
      (certified || !(execution->flags & TALOS_RT_EXECUTION_DPI_EXPORTS));
  const bool observedRun = certified && !sourceRun;
  // The native writer index describes resolved net writes, including
  // collapsed aliases. The same root subscription consumes publications
  // from those retained source writers and the runtime net resolver
  // (IEEE 1800-2023 38.36.1, lines 74040–74048).
  if (!sourceRun && !observedRun) {
    if (execution && (execution->flags & TALOS_RT_EXECUTION_DPI_EXPORTS)) {
      std::string taskName;
      if (execution->reserved >= sizeof(*execution)) {
        uintptr_t base = reinterpret_cast<uintptr_t>(execution);
        if (execution->reserved <=
            std::numeric_limits<uintptr_t>::max() - base) {
          uintptr_t address = base + static_cast<uintptr_t>(execution->reserved);
          if (address % alignof(talos_rt_execution_extension_v1) == 0) {
            auto *extension =
                reinterpret_cast<const talos_rt_execution_extension_v1 *>(
                    address);
            if (extension->version == TALOS_RT_EXECUTION_EXTENSION_VERSION &&
                extension->size == sizeof(*extension) && extension->exports) {
              for (uint64_t i = 0; i != extension->export_count; ++i) {
                const auto &entry = extension->exports[i];
                if ((entry.flags & TALOS_RT_EXPORT_TASK) == 0)
                  continue;
                const uint8_t *nameData = nullptr;
                uint64_t nameSize = 0;
                if (talos_rt_cached_code_unit_name(
                        state->context, entry.code_unit_id, &nameData,
                        &nameSize) == TALOS_RT_OK &&
                    nameData && nameSize != 0) {
                  TALOS_RT_TRY {
                    taskName.assign(reinterpret_cast<const char *>(nameData),
                                    static_cast<size_t>(nameSize));
                  }
                  TALOS_RT_CATCH_ALL { taskName.clear(); }
                  break;
                }
              }
            }
          }
        }
      }
      if (!taskName.empty()) {
        std::string message;
        TALOS_RT_TRY {
          message =
              "value change callbacks are not supported with exported task '" +
              taskName + "'";
        }
        TALOS_RT_CATCH_ALL { message.clear(); }
        setError(state,
                 !message.empty()
                     ? message.c_str()
                     : "value change callbacks are not supported with an "
                       "exported task");
      } else {
        setError(state,
                 "value change callbacks are not supported when an exported "
                 "function or task can change design variables, wait, or call "
                 "C code or class methods");
      }
    } else {
      setError(state, "value change callbacks are not supported in this design");
    }
    return nullptr;
  }
  auto *source = findHandle(data->obj);
  if (!source)
    return nullptr;
  VPIValueChangeRegistration record;
  record.callback.reason = cbValueChange;
  record.callback.routine = data->cb_rtn;
  record.callback.userData = data->user_data;
  record.callback.time.type = data->time->type;
  record.target = target;
  record.requestedFormat = data->value->format;
  if (data->time->type == vpiScaledRealTime) {
    int32_t precision = 0;
    auto scope = timeScopeFor(source);
    if (!scope || !globalTimeExponent(state, precision)) {
      setError(state, "the time scale of the watched object is not known");
      return nullptr;
    }
    record.callback.ticksPerUnit =
        std::pow(10.0L, static_cast<long double>(scope->timeUnit) - precision);
  }
  if (isIndexedArrayMember(source) && propertyFor(source, vpiArrayMember)) {
    bool indexed = false;
    for (auto step = source->selectionSteps.rbegin();
         step != source->selectionSteps.rend(); ++step)
      if (step->arrayDimension) {
        if (step->index < INT32_MIN || step->index > INT32_MAX)
          break;
        record.callback.index = static_cast<PLI_INT32>(step->index);
        indexed = true;
        break;
      }
    if (!indexed) {
      setError(
          state,
          "value change callbacks are not supported for this array element");
      return nullptr;
    }
  }
  struct Rollback {
    VPIState *state;
    VPIValueChangeRoot *root = nullptr;
    uint64_t id = 0;
    uintptr_t token = 0;
    bool counted = false, demand = false, committed = false;
    ~Rollback() {
      if (committed)
        return;
      if (token)
        state->handles.recycleCallback(token);
      if (id)
        state->valueChanges.remove(id);
      if (root) {
        if (counted)
          --root->registrations;
        if (!root->registrations) {
          talos_rt_unregister_signal_wait_unlocked(state->context,
                                                   root->subscriptions);
          resetValueChangeSpan(*root);
        }
      }
      if (demand)
        releaseObservationDemand(state, cbValueChange);
    }
  } rollback{state};
  TALOS_RT_TRY {
    // Code that publishes the watched bits and then drives a VPI-writable
    // gate's site in the same activation moves to bytecode first: this
    // callback may give that gate delays (38.32) between the two.
    if (talos_rt_vpi_gate_watch_unlocked(state->context, target.selectedOffset,
                                         target.selectedWidth) != TALOS_RT_OK) {
      setError(
          state,
          "value change callbacks are not supported on this object, "
          "because the same code drives a gate whose delays VPI can change",
          vpiSystem);
      return nullptr;
    }
    auto &binding = source->changeBinding;
    if (!binding || binding->target.object.offset != target.object.offset ||
        binding->target.selectedOffset != target.selectedOffset ||
        binding->target.selectedWidth != target.selectedWidth ||
        binding->target.objectType != target.objectType) {
      auto created = std::make_shared<VPIValueChangeBinding>();
      created->object = *source;
      created->object.changeBinding.reset();
      created->exposedToken = source->token;
      created->target = target;
      binding = std::move(created);
    }
    record.binding = binding;
    auto &ownedRoot = state->valueChangeRoots[target.rootStateOffset];
    if (!ownedRoot) {
      ownedRoot = std::make_unique<VPIValueChangeRoot>();
      ownedRoot->offset = target.rootStateOffset;
      ownedRoot->width = target.rootWidth;
    }
    auto &root = *ownedRoot;
    rollback.root = &root;
    if (root.width != target.rootWidth || root.registrations == UINT32_MAX) {
      setError(state,
               "callback root geometry or registration capacity exhausted");
      return nullptr;
    }
    // The span after this registration: the union of the registrations'
    // selected ranges (relative to the root).
    const uint64_t relStart = target.selectedOffset - target.rootStateOffset;
    const uint64_t relEnd = relStart + target.selectedWidth;
    uint64_t spanStart = relStart, spanEnd = relEnd;
    bool newSpan = !root.registrations;
    if (root.registrations &&
        (relStart < root.spanStart || relEnd > root.spanEnd)) {
      spanStart = std::min(relStart, root.spanStart);
      spanEnd = std::max(relEnd, root.spanEnd);
      newSpan = true;
    }
    if (!root.registrations) {
      if (observedRun && state->phase == VPIPhase::Running &&
          !watchCanBeginUnlocked(state->context)) {
        setError(state, "a value change callback cannot be registered from "
                        "this call while a process runs");
        return nullptr;
      }
      const uint64_t global = talos_rt_stable_handle_encode(
          TALOS_RT_STABLE_HANDLE_GLOBAL, 0, root.offset);
      const uint64_t canonical = talos_rt_canonical_state_handle_unlocked(
          state->context, root.offset, root.width);
      if (global == UINT64_MAX || canonical == UINT64_MAX ||
          !talos_rt_register_vpi_signal_subscription_unlocked(
              state->context, global, root.width, root.offset,
              root.subscriptions) ||
          (canonical != global &&
           !talos_rt_register_vpi_signal_subscription_unlocked(
               state->context, canonical, root.width, root.offset,
               root.subscriptions))) {
        setError(state, "could not subscribe to callback root", vpiSystem);
        return nullptr;
      }
    }
    // A span that grows under live registrations first publishes any change
    // of the old span to them, so the new snapshot drops no change they have
    // not been sent.
    if (newSpan && root.registrations &&
        !talos_rt_vpi_capture_change_unlocked(state->context, root.offset)) {
      setError(state, "callback root state is unavailable");
      return nullptr;
    }
    if (newSpan && !snapshotValueChangeSpan(state, root, target.fourState,
                                            spanStart, spanEnd)) {
      setError(state, "callback root state is unavailable");
      return nullptr;
    }
    rollback.id = state->valueChanges.add(root.offset, std::move(record));
    if (!rollback.id) {
      setError(state, "callback registration identity space exhausted",
               vpiSystem);
      return nullptr;
    }
    ++root.registrations;
    rollback.counted = true;
    auto *stored = state->valueChanges.find(rollback.id);
    stored->callback.id = rollback.id;
    auto result = makeValueChangeCallbackHandle(state, rollback.id);
    if (!result)
      return nullptr;
    rollback.token = stored->publicToken = reinterpret_cast<uintptr_t>(result);
    const bool handsOff = observedRun && root.registrations == 1 &&
                          state->phase == VPIPhase::Running &&
                          callbackBoundary(state) == CallbackBoundary::None;
    if (handsOff) {
      if (state->watchHandoffTime != state->context->schedulerTime) {
        state->watchHandoffRoots.clear();
        if (state->context->vpiNBACapture & kVPINBACapturePending)
          clearVPINBACaptureUnlocked(state->context);
      }
      state->watchHandoffRoots.reserve(state->watchHandoffRoots.size() + 1);
    }
    if (observedRun && root.registrations == 1) {
      std::vector<uint32_t> roots, actors;
      auto status = talos_rt_observe_writers_unlocked(
          state->context, root.offset, root.width, target.isNet, roots, actors);
      if (status != TALOS_RT_OK) {
        setError(state,
                 "value change callbacks are not supported on this object");
        return nullptr;
      }
      root.ownerChecksAtAttach =
          state->context->observedWriters->nativeOwnerChecks;
      state->context->observedWriters->planesHoldPublished =
          planesHoldPublished;
      root.watchedRoots = std::move(roots);
      root.watchedActors = std::move(actors);
      root.resolvedNet = target.isNet;
      // From now on the writers publish each change, but an update that
      // generated code beneath this registration staged before it commits
      // through the coordinator's publishing barrier
      // (VPIState::watchHandoffRoots).
      if (handsOff) {
        auto *context = state->context;
        const uint64_t now = context->schedulerTime;
        state->watchHandoffRoots.push_back(root.offset);
        state->watchHandoffTime = now;
        context->vpiNBACapture |= kVPINBACapturePending;
        context->vpiNBACaptureTime = now;
        context->vpiNBAHandoffRoot = nbaHandoffRoot;
        // A coordinator running beneath with a word that passes its NBA cut
        // (a generated loop's step, a single step) asks there instead.
        armCaptureYieldWordUnlocked(context);
      }
    }
    rollback.demand = true;
    acquireObservationDemand(state, cbValueChange);
    rollback.committed = true;
    return result;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "value-change callback registry is out of memory",
             vpiSystem);
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "could not register value-change callback", vpiInternal);
  }
  return nullptr;
}

PLI_INT32 removeValueChangeCallback(VPIState *state, __vpiHandle *handle) {
  ContextMutexLock lock(state->context);
  const auto id = handle->cursor.offset;
  auto *record = state->valueChanges.find(id);
  if (!record) {
    setError(state, "VPI callback was already removed");
    state->handles.recycleCallback(handle->token);
    return 0;
  }
  const uintptr_t primary = record->publicToken;
  auto found = state->valueChangeRoots.find(record->target.rootStateOffset);
  if (found == state->valueChangeRoots.end() || !found->second ||
      !found->second->registrations) {
    setError(state, "callback root ownership is invalid", vpiInternal);
    return 0;
  }
  // Reclaim iterator handles even when the application correctly avoids
  // releasing them after removal made them invalid (LRM 38.38-38.39).
  for (uintptr_t alias : record->aliasTokens)
    state->handles.recycleCallback(alias);
  state->valueChanges.remove(id);
  auto &root = *found->second;
  if (!--root.registrations) {
    resetValueChangeSpan(root);
    talos_rt_unregister_signal_wait_unlocked(state->context,
                                             root.subscriptions);
    if (!root.watchedRoots.empty()) {
      if (state->context->signalDiagnosticsReport)
        std::fprintf(
            stderr,
            "talos-vpi-watch writers=%zu actors=%zu native_owner_checks=%llu\n",
            root.watchedActors.size(),
            state->context->nativeScheduleActors.size(),
            static_cast<unsigned long long>(
                state->context->observedWriters->nativeOwnerChecks -
                root.ownerChecksAtAttach));
      talos_rt_unobserve_writers_unlocked(
          state->context, root.resolvedNet, root.watchedRoots, root.watchedActors);
    }
  }
  state->handles.recycleCallback(primary);
  releaseObservationDemand(state, cbValueChange);
  return 1;
}

// Bits [offset, offset + width) of a plane into out[0, (width + 63) / 64),
// from bit 0 of the result.
void extractValueChangeWindow(const uint64_t *plane, uint64_t offset,
                              uint64_t width, uint64_t *out) {
  const size_t count = (width + 63) / 64;
  for (size_t limb = 0; limb != count; ++limb) {
    const uint64_t bit = offset + limb * 64;
    const unsigned shift = bit % 64;
    const uint64_t bits = std::min<uint64_t>(64, width - limb * 64);
    uint64_t part = plane[bit / 64] >> shift;
    if (shift && bits > 64 - shift)
      part |= plane[bit / 64 + 1] << (64 - shift);
    out[limb] = bits == 64 ? part : part & ((uint64_t{1} << bits) - 1);
  }
}

// Callback payload of a selection wider than 64 bits. Owned by one callback
// invocation, so VPI calls the callback makes cannot invalidate it. The
// results match vpi_get_value on the same object and format.
struct WideCallbackValue {
  std::vector<uint64_t> value, unknown;
  std::vector<s_vpi_vecval> vector;
  std::string string;
  s_vpi_time time{};

  bool format(s_vpi_value &out, uint64_t width, bool isSigned) {
    switch (out.format) {
    case vpiSuppressVal:
      return true;
    case vpiVectorVal: {
      vector.resize((width + 31) / 32);
      for (size_t word = 0; word != vector.size(); ++word) {
        uint32_t a = 0, b = 0;
        for (unsigned bit = 0; bit != 32; ++bit) {
          const uint64_t absolute = word * 32 + bit;
          if (absolute >= width)
            break;
          const bool v = logicBit(value, absolute);
          const bool u = logicBit(unknown, absolute);
          a |= static_cast<uint32_t>(v != u) << bit;
          b |= static_cast<uint32_t>(u) << bit;
        }
        vector[word] = {a, b};
      }
      out.value.vector = vector.data();
      return true;
    }
    case vpiIntVal:
      out.value.integer =
          static_cast<PLI_INT32>(static_cast<uint32_t>(value[0] & ~unknown[0]));
      return true;
    case vpiScalarVal: {
      const bool v = logicBit(value, 0), u = logicBit(unknown, 0);
      out.value.scalar = !u ? (v ? vpi1 : vpi0) : (v ? vpiZ : vpiX);
      return true;
    }
    case vpiRealVal:
      out.value.real =
          static_cast<double>(logicToReal(value, unknown, width, isSigned));
      return true;
    case vpiBinStrVal:
    case vpiOctStrVal:
    case vpiHexStrVal:
      if (!formatRadixValue(string, value, unknown, width,
                            out.format == vpiBinStrVal   ? 1
                            : out.format == vpiOctStrVal ? 3
                                                         : 4))
        return false;
      out.value.str = string.data();
      return true;
    case vpiDecStrVal:
      formatDecimalValue(string, value, unknown, width, isSigned);
      out.value.str = string.data();
      return true;
    case vpiStringVal: {
      const size_t bytes = (width + 7) / 8;
      string.assign(bytes, '\0');
      for (size_t byte = 0; byte != bytes; ++byte) {
        uint8_t character = 0;
        for (unsigned bit = 0; bit != 8; ++bit) {
          const uint64_t absolute = byte * 8 + bit;
          if (absolute < width && logicBit(value, absolute) &&
              !logicBit(unknown, absolute))
            character |= uint8_t{1} << bit;
        }
        string[bytes - 1 - byte] =
            character == 0 ? ' ' : static_cast<char>(character);
      }
      out.value.str = string.data();
      return true;
    }
    case vpiTimeVal: {
      const uint64_t integral = value[0] & ~unknown[0];
      time = {};
      time.type = vpiSimTime;
      time.high = static_cast<PLI_UINT32>(integral >> 32);
      time.low = static_cast<PLI_UINT32>(integral);
      out.value.time = &time;
      return true;
    }
    default:
      return false;
    }
  }
};

} // namespace

VPIChangeBatch::VPIChangeBatch(talos_rt_context *context) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (state && !state->collectingValueChanges) {
    state->collectingValueChanges = true;
    owner = context;
  }
}

VPIChangeBatch::~VPIChangeBatch() {
  if (!owner)
    return;
  auto *state = static_cast<VPIState *>(owner->vpiState);
  state->collectingValueChanges = false;
  if (state->valueChanges.pendingCount() &&
      owner->schedulerStatus == TALOS_RT_OK && !std::uncaught_exceptions())
    deliverValueChanges(state, false);
}

extern "C" uint32_t talos_rt_v1_vpi_changes_hold(talos_rt_context *context) {
  auto *state = context ? static_cast<VPIState *>(context->vpiState) : nullptr;
  // Callbacks are registered and delivered on the simulation thread only.
  if (!state || state->collectingValueChanges)
    return 0;
  state->collectingValueChanges = true;
  return 1;
}

extern "C" void talos_rt_v1_vpi_changes_release(talos_rt_context *context,
                                                uint32_t held) {
  if (!held)
    return;
  auto *state = static_cast<VPIState *>(context->vpiState);
  state->collectingValueChanges = false;
  if (!state->valueChanges.pendingCount())
    return;
  ContextMutexLock lock(context);
  if (context->schedulerStatus == TALOS_RT_OK)
    deliverValueChanges(state, false);
}

// A context import can call an export directly or from a VPI callback.
// Only calls above the export are still processing the current publication.
// An import nested inside the export has its own active DPI call (35.7).
static bool executingExport(const VPIState &state) {
  if (!activeDpiCall || !activeDpiCall->executingExport ||
      activeDpiCall->context != state.context || state.exports.empty())
    return false;
  const auto &entry = state.exports.back();
  return state.callDepth == entry.callDepth &&
         state.callbackDepth == entry.callbackDepth;
}

bool vpi::deliverValueChanges(VPIState *state, bool applicationReturned) {
  if (!state || state != currentState())
    return true;
  state->valueChangeFencePending = false;
  auto *context = state->context;
  // A blocking store in an export publishes before the next statement
  // (4.9.3, 38.36.1), even though the C caller has not yet returned.
  if (state->collectingValueChanges || context->observerDepth)
    return true;
  if ((state->callDepth || state->callbackDepth ||
       (!applicationReturned && activeDpiCall)) &&
      !executingExport(*state))
    return true;
  // The snapshot flush resumes delivery after retention commits its image.
  if (context->exactEvents && !context->exactEvents->snapshots.empty())
    return true;
  TALOS_RT_TRY {
    state->valueChanges.drain(
        [&](uint64_t, VPIValueChangeRegistration &record,
            const talos::runtime::VPIPackedChangePublication &event) {
          if (context->schedulerStatus != TALOS_RT_OK ||
              context->destroyPending ||
              talos_rt_v1_scheduler_termination_requested(context))
            return;
          // The publication covers the root's span as it stood when the
          // change was captured. This record was registered before that
          // capture (the queue visits only the registration frontier
          // captured with the publication), and registering widens the span
          // to include the record's range before the record exists; the span
          // only grows while any registration is live, and a reset needs
          // every registration gone, so no record that is visited can
          // predate a reset that its publication follows. So the record's
          // range lies in [base, base + width); the check is defensive.
          const uint64_t selected =
              record.target.selectedOffset - record.target.rootStateOffset;
          if (selected < event.base)
            return;
          const unsigned offset = static_cast<unsigned>(selected - event.base);
          const unsigned width = record.target.selectedWidth;
          if (!event.changes(offset, width))
            return;
          const auto callback = record.callback;
          s_vpi_time time{};
          time.type = callback.time.type;
          if (time.type == vpiSimTime) {
            time.high = static_cast<PLI_UINT32>(event.time >> 32);
            time.low = static_cast<PLI_UINT32>(event.time);
          } else if (time.type == vpiScaledRealTime) {
            time.real = static_cast<double>(event.time / callback.ticksPerUnit);
          }
          talos::runtime::VPIPackedCallbackValue storage;
          // Only a window wider than 64 bits needs heap storage.
          std::optional<WideCallbackValue> wideStorage;
          s_vpi_value value{};
          value.format = record.target.valueFormat;
          // Use the bits captured at the change, even if another write has
          // already occurred by the time the callback runs (38.36.1).
          auto format = [&](uint64_t bits, uint64_t unknown) {
            if (record.target.realPayload)
              return decodeRealBits(&record.binding->object,
                                    record.target.objectType, width, bits,
                                    value.value.real);
            return storage.format(value, width, record.target.isSigned, bits,
                                  unknown);
          };
          bool formatted;
          if (event.width <= 64) {
            formatted =
                format(event.newValue >> offset, event.newUnknown >> offset);
          } else if (width <= 64) {
            uint64_t windowValue = 0, windowUnknown = 0;
            extractValueChangeWindow(event.newValueWords(), offset, width,
                                     &windowValue);
            extractValueChangeWindow(event.newUnknownWords(), offset, width,
                                     &windowUnknown);
            formatted = format(windowValue, windowUnknown);
          } else {
            wideStorage.emplace();
            const size_t count = (width + 63) / 64;
            wideStorage->value.resize(count);
            wideStorage->unknown.resize(count);
            extractValueChangeWindow(event.newValueWords(), offset, width,
                                     wideStorage->value.data());
            extractValueChangeWindow(event.newUnknownWords(), offset, width,
                                     wideStorage->unknown.data());
            formatted =
                wideStorage->format(value, width, record.target.isSigned);
          }
          if (!formatted) {
            context->schedulerStatus = TALOS_RT_INVALID_ARGUMENT;
            return;
          }
          s_cb_data invocation{};
          invocation.reason = cbValueChange;
          invocation.cb_rtn = callback.routine;
          invocation.obj = valueChangeObject(state, *record.binding);
          invocation.time = time.type == vpiSuppressTime ? nullptr : &time;
          invocation.value = value.format == vpiSuppressVal ? nullptr : &value;
          invocation.index = callback.index;
          invocation.user_data = callback.userData;
          if (!invocation.obj) {
            context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
            return;
          }
          if (talos_rt_count_value_change_unlocked(context) != TALOS_RT_OK)
            return;
          // While an export is suspended, its value callback runs in the
          // calling import's scope and can call another export (35.5.3).
          // Changes it causes drain when this callback returns (38.36.1).
          auto *caller = executingExport(*state) ? activeDpiCall : nullptr;
          auto *scope = caller ? caller->scope : nullptr;
          if (caller)
            caller->executingExport = false;
          ++state->callbackDepth;
          const bool previousCallback = context->vpiTimeCallbackActive;
          context->vpiTimeCallbackActive = true;
          {
            ManagedRunHoldPause pause;
            ApplicationCallback running(state);
            TALOS_RT_TRY { (void)callback.routine(&invocation); }
            TALOS_RT_CATCH_ALL {
              setError(state, "VPI callback raised an exception", vpiInternal);
              context->schedulerStatus = TALOS_RT_FATAL;
            }
          }
          if (caller) {
            caller->scope = scope;
            caller->executingExport = true;
          }
          context->vpiTimeCallbackActive = previousCallback;
          runPendingReset(state);
          --state->callbackDepth;
        });
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    setError(state, "value-change callback delivery is out of memory",
             vpiSystem);
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    setError(state, "value-change callback delivery failed", vpiInternal);
    context->schedulerStatus = TALOS_RT_FATAL;
  }
  refreshCallbackIngress(state);
  refreshTimeCallbackDeadline(state);
  return context->schedulerStatus == TALOS_RT_OK;
}

/// Captures the changes the NBA barrier made to the roots first watched in
/// this slot after their updates were staged (VPIState::watchHandoffRoots),
/// and delivers them when `deliver`. `last`: the staging that preceded the
/// watches has committed.
static talos_rt_status captureNBAHandoffUnlocked(talos_rt_context *context,
                                                 bool last, bool deliver) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!(context->vpiNBACapture & kVPINBACapturePending) || !state ||
      state->watchHandoffTime != context->schedulerTime)
    return TALOS_RT_OK;
  // Use offset 0, width 1 only when a fence was already pending on entry.
  // In that case no root in this scan installs a new marker.
  uint64_t published = 0, publishedWidth = 1;
  for (uint64_t alias : state->watchHandoffRoots) {
    auto found = state->valueChangeRoots.find(alias);
    if (found == state->valueChangeRoots.end() || !found->second)
      continue;
    // The barrier stored the update in the generated planes; a runtime copy
    // of its own takes it from there before the comparison.
    const auto &root = *found->second;
    refreshCleanRootsFromGeneratedPlanesUnlocked(
        context, root.offset + root.spanStart, root.spanEnd - root.spanStart);
    const bool fenced = state->valueChangeFencePending;
    if (!talos_rt_vpi_capture_change_unlocked(context, alias))
      return context->schedulerStatus;
    if (!fenced && state->valueChangeFencePending) {
      published = root.offset;
      publishedWidth = root.width;
    }
  }
  if (last) {
    // The staging that preceded the watches has committed.
    state->watchHandoffRoots.clear();
    clearVPINBACaptureUnlocked(context);
  }
  if (!deliver || !state->valueChangeFencePending)
    return TALOS_RT_OK;
  // The first root that sets the fence supplies the signal range. One zero
  // marker drains all captured VPI changes regardless of range. Native and
  // design computed waiters still check overlap and requeue nonmatches for
  // their own signal publications.
  if (!talos_rt_notify_observer_signal_unlocked(
          context,
          talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_GLOBAL, 0,
                                        static_cast<int64_t>(published)),
          publishedWidth))
    return context->schedulerStatus;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status
talos_rt_v1_vpi_capture_nba_commit(talos_rt_context *context, uint32_t last,
                                   uint32_t next) {
  if (!context)
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  // Each NBA update is its own update event, performed in execution order
  // (IEEE 1800-2023 4.6(b), lrm-2023.txt:3833), and a value-change callback
  // is executed immediately when its change occurs (4.10,
  // lrm-2023.txt:4002-4005; 38.36.1 cbValueChange, lrm-2023.txt:74046). So
  // the change reaches a read-only client after the complete assignment
  // and before generated code starts the next one. As in the generic
  // drain's observer fence (runScheduler), a live read in the
  // callback must not see a later update. The handoff vector is not iterated
  // while client code runs, since a registration there can grow it. A
  // callback can register a first watch on a root with records still
  // pending: that root joins the handoff set with its registration snapshot,
  // and the next capture call reports those records.
  //
  // FIXME: Full mode still queues delivery until after the barrier. Live
  // reads can see later updates and vpiFinish can arrive too late (38.15,
  // lrm-2023.txt:71845-71849 and 38.4, lrm-2023.txt:71263-71266). Immediate
  // delivery needs exact replay of the remaining assignments after client
  // writes. Generated stores ignore override masks and could overwrite a
  // callback's force before release (10.6.2, lrm-2023.txt:16472-16473).
  const auto *execution = context->execution;
  // The publication to the waits can already run callbacks.
  const bool terminating = talos_rt_v1_scheduler_termination_requested(context);
  talos_rt_status status =
      talos_rt_v1_scheduler_publish_nba_commit(context, next);
  if (status != TALOS_RT_OK)
    return status;
  status = captureNBAHandoffUnlocked(
      context, last != 0,
      execution && !(execution->flags & TALOS_RT_EXECUTION_VPI_WRITE));
  // A callback that ended the simulation (vpi_control(vpiFinish) or
  // vpiStop, 38.4, lrm-2023.txt:71259-71266) ends it before a later update is
  // committed, as the generic drain stops between records: the barrier
  // returns where it stands with the coordinator's stopped status.
  if (status == TALOS_RT_OK && !terminating &&
      talos_rt_v1_scheduler_termination_requested(context))
    return TALOS_RT_TIER_UNAVAILABLE;
  return status;
}

bool talos_rt_vpi_client_may_observe_updates_unlocked(
    const talos_rt_context *context) {
  const auto *state = static_cast<const VPIState *>(context->vpiState);
  if (!state)
    return false;
  const auto *execution = context->execution;
  constexpr uint32_t readOnly = TALOS_RT_EXECUTION_VPI_READ |
                                TALOS_RT_EXECUTION_VPI_PUBLISHING_WRITERS;
  if (!execution ||
      (execution->flags & (readOnly | TALOS_RT_EXECUTION_VPI_WRITE)) !=
          readOnly)
    return true;
  // A slot capture (a watch registered this slot, possibly removed again)
  // can hold later NBA events behind generated staging
  // (kVPINBACaptureHolding); a replay shortcut that skips or merges records
  // must not pass over one, or a held update would lose its place in execution
  // order (IEEE 1800-2023 4.6(b)).
  return state->valueChanges.size() != 0 || context->vpiObservationDemand ||
         context->observedWriters || context->vpiNBACapture != 0;
}

bool talos_rt_vpi_capture_change_unlocked(talos_rt_context *context,
                                          uint64_t alias) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state || state != currentState()) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return false;
  }
  auto found = state->valueChangeRoots.find(alias);
  if (found == state->valueChangeRoots.end() || !found->second ||
      !found->second->registrations)
    return true;
  auto &root = *found->second;
  uint64_t value = 0, unknown = 0;
  const uint64_t spanWidth = root.spanEnd - root.spanStart;
  const uint64_t spanOffset = root.offset + root.spanStart;
  const bool wide = spanWidth > 64;
  const size_t count = (spanWidth + 63) / 64;
  if (wide) {
    if (root.wide.size() != 4 * count ||
        !readWideValueChangeSpan(state, spanOffset, spanWidth,
                                 root.wide.data() + 2 * count,
                                 root.wide.data() + 3 * count)) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    if (std::equal(root.wide.begin(), root.wide.begin() + 2 * count,
                   root.wide.begin() + 2 * count))
      return true;
  } else {
    if (!readValueChangeSpan(state, spanOffset, spanWidth, value, unknown)) {
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
      return false;
    }
    if (value == root.value && unknown == root.unknown)
      return true;
  }
  TALOS_RT_TRY {
    talos::runtime::VPIPackedChangePublication publication{
        alias,
        root.value,
        root.unknown,
        value,
        unknown,
        context->schedulerTime,
        static_cast<uint32_t>(spanWidth),
        static_cast<uint32_t>(root.spanStart)};
    if (wide)
      publication.words = root.wide.data();
    if (!state->valueChanges.publish(publication)) {
      context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
      return false;
    }
    if (wide)
      std::copy(root.wide.begin() + 2 * count, root.wide.end(),
                root.wide.begin());
    root.value = value;
    root.unknown = unknown;
    refreshCallbackIngress(state);
    context->nextVPITimeCallback = context->schedulerTime;
    // An enclosing application callback is suspended during an export.
    if (!state->valueChangeFencePending && !state->collectingValueChanges &&
        (!state->callbackDepth || executingExport(*state))) {
      // Zero is reserved in the existing observer-fence queue. It is never
      // looked up as a SystemVerilog task or given process identity.
      context->pendingDesignComputedWaiters.push_back(0);
      state->valueChangeFencePending = true;
    }
    return true;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL { context->schedulerStatus = TALOS_RT_FATAL; }
  return false;
}

talos_rt_status
talos_rt_vpi_sync_quiet_change_unlocked(talos_rt_context *context,
                                        uint64_t offset, uint64_t width) {
  auto *state = static_cast<VPIState *>(context->vpiState);
  if (!state)
    return TALOS_RT_OK;
  // The next notifying write compares against the quiet put's new value
  // (lrm-2023.txt:73865–73871,74040–74048). Update only snapshot bits the put
  // covered and leave the delivery queue alone.
  for (const auto &[alias, entry] : state->valueChangeRoots) {
    if (!entry || !entry->registrations)
      continue;
    VPIValueChangeRoot &root = *entry;
    const uint64_t begin = root.offset + root.spanStart;
    const uint64_t end = root.offset + root.spanEnd;
    const uint64_t overlap = std::min(end, offset + width);
    const uint64_t spanWidth = end - begin;
    const size_t limbs = (spanWidth + 63) / 64;
    const bool wide = spanWidth > 64;
    for (uint64_t bit = std::max(begin, offset); bit < overlap;) {
      const size_t word = (bit - begin) / 64;
      const unsigned shift = (bit - begin) % 64;
      const uint64_t count = std::min<uint64_t>(overlap - bit, 64 - shift);
      uint64_t value = 0, unknown = 0;
      if (!readValueChangeSpan(state, bit, count, value, unknown) ||
          (wide && root.wide.size() != 4 * limbs))
        return TALOS_RT_INVALID_HANDLE;
      const uint64_t mask =
          (count == 64 ? UINT64_MAX : (uint64_t{1} << count) - 1) << shift;
      auto &oldValue = wide ? root.wide[word] : root.value;
      auto &oldUnknown = wide ? root.wide[limbs + word] : root.unknown;
      oldValue = (oldValue & ~mask) | (value << shift);
      oldUnknown = (oldUnknown & ~mask) | (unknown << shift);
      bit += count;
    }
  }
  return TALOS_RT_OK;
}

bool talos_rt_vpi_deliver_changes_unlocked(talos_rt_context *context) {
  return deliverValueChanges(static_cast<VPIState *>(context->vpiState), false);
}

bool talos_rt_vpi_client_returned_unlocked(talos_rt_context *context) {
  return deliverValueChanges(static_cast<VPIState *>(context->vpiState), true);
}

talos_rt_status talos_rt_vpi_after_client_return(talos_rt_context *context,
                                                 talos_rt_status status) {
  // VPI runs on the simulation thread: the flag is read before locking.
  if (!static_cast<VPIState *>(context->vpiState)->pendingClientReturn)
    return status;
  std::lock_guard<TalosContextMutex> lock(context->mutex);
  if (!talos_rt_vpi_client_returned_unlocked(context) && status == TALOS_RT_OK)
    return context->schedulerStatus;
  return status;
}
