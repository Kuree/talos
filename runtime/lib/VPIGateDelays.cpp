//===- VPIGateDelays.cpp - Delays VPI gives gates without delays ---------===//
//
// IEEE 1800-2023 38.32 lets vpi_put_delays set the delays of a primitive. A
// gate without a delay specification has zero delays (28.16, lrm-2023.txt:
// 56479), and its generated code drives plainly: it has no delay cells, so a
// design VPI may write runs exactly as one it may not. Its bytecode marks
// each output drive (TALOS_RT_DB_STORE_STATE_VPI_GATE_SITE), and the drive
// goes through the gate's inertial site once the gate has delays.
//
// The first vpi_put_delays to such a gate stores its delays here and moves
// the processes whose bodies drive it to bytecode through their bytecode
// continuations, all of their continuations. The runtime executes every
// process and AOT actor through that selection, so this is enough unless
// generated plan code (a fused kernel or eval body) also drives the gate
// (TALOS_RT_VPI_GATE_SITE_PLAN_CODE). Then a write-capable eval plan that
// takes runtime deadlines as checkpoints keeps every other owner native: the
// roots the moved actors write stay disturbed, so its coordinator transfers
// each owner that runs one of them to its source route (OwnerRevocation.cpp),
// which executes the actor on bytecode. Any other such plan cannot route a
// single actor, so it deoptimizes to the runtime scheduler at its next
// boundary.
//
//===----------------------------------------------------------------------===//

#include "VPIGateDelays.h"
#include "OwnerRevocation.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"

#include <algorithm>
#include <cstdio>

namespace {

// The bytecode functions VPI-writable gate `codeUnit` is driven from.
std::pair<const uint64_t *, const uint64_t *>
gateFunctions(const talos_rt_context *context, uint64_t codeUnit) {
  const uint64_t *begin = context->vpiGateFunctions;
  const uint64_t *end =
      begin + context->vpiGateFunctionCount * TALOS_RT_VPI_GATE_FUNCTION_WORDS;
  auto key = [](const uint64_t *record) { return record[0]; };
  uint64_t low = 0, high = context->vpiGateFunctionCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (key(begin + middle * TALOS_RT_VPI_GATE_FUNCTION_WORDS) < codeUnit)
      low = middle + 1;
    else
      high = middle;
  }
  const uint64_t *first = begin + low * TALOS_RT_VPI_GATE_FUNCTION_WORDS;
  const uint64_t *last = first;
  while (last != end && key(last) == codeUnit)
    last += TALOS_RT_VPI_GATE_FUNCTION_WORDS;
  return {first, last};
}

// The process body an actor slot or process runs: an AOT actor suspended in a
// callee keeps its own body.
const talos_rt_process_instance_v1 *
processBody(const talos_rt_context *context,
            const ScheduledProcess &scheduled) {
  uint32_t slot = scheduled.aotActorSlot;
  if (slot == UINT32_MAX || slot >= context->nativeScheduleActors.size())
    return scheduled.instance;
  if (const auto *owner = context->nativeScheduleActors[slot])
    return owner;
  if (scheduled.suspendedAOTActorSlot == slot && !scheduled.callers.empty())
    return scheduled.callers.front();
  return scheduled.instance;
}

bool movedToBytecode(const talos_rt_context *context,
                     const talos_rt_process_instance_v1 *body) {
  const auto &functions = context->vpiGateDelays->bytecodeFunctions;
  return body && body->descriptor && body->descriptor->design_bytecode &&
         std::binary_search(functions.begin(), functions.end(),
                            body->descriptor->design_bytecode->function);
}

// Record the roots a moved AOT actor writes. Owners that run the actor, as
// their own or as a member they subsume, have a row on each such root.
void recordWrittenRoots(talos_rt_context *context, uint32_t slot,
                        std::vector<uint32_t> &added) {
  VPIGateDelayState &gates = *context->vpiGateDelays;
  if (!context->nativeScheduleActorRoots ||
      slot >= context->nativeScheduleActorRootRanges.size()) {
    gates.unscopedWriter = true;
    return;
  }
  auto [first, end] = context->nativeScheduleActorRootRanges[slot];
  for (uint64_t index = first; index != end; ++index) {
    const talos_rt_static_actor_root &row =
        context->nativeScheduleActorRoots[index];
    if (row.flags & TALOS_RT_STATIC_ROOT_UNSCOPED)
      gates.unscopedWriter = true;
    else if ((row.flags & TALOS_RT_STATIC_ROOT_WRITE) &&
             gates.writtenRoots.insert(row.static_state).second)
      added.push_back(row.static_state);
  }
}

// Whether the native plan can keep every owner but the moved ones native: a
// write-capable eval plan transfers single owners, and one that takes runtime
// deadlines as checkpoints runs the inertial transitions the moved actors
// schedule at their times.
bool routesSingleActors(const talos_rt_context *context) {
  return context->nativeOwnerRevocation &&
         (context->nativeSchedulePlan->flags &
          TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL);
}

} // namespace

bool talos_rt_vpi_gate_root_written(const talos_rt_context *context,
                                    uint32_t root) {
  return context->vpiGateDelays &&
         context->vpiGateDelays->writtenRoots.count(root);
}

bool talos_rt_vpi_gate_unscoped_writer(const talos_rt_context *context) {
  return context->vpiGateDelays && context->vpiGateDelays->unscopedWriter;
}

talos_rt_status
talos_rt_vpi_gate_bind_process_unlocked(talos_rt_context *context,
                                        ScheduledProcess &scheduled) {
  if (!context->vpiGateDelays)
    return TALOS_RT_OK;
  const talos_rt_process_instance_v1 *body = processBody(context, scheduled);
  if (!movedToBytecode(context, body))
    return TALOS_RT_OK;
  if (!(body->descriptor->available_tiers & TALOS_RT_TIER_MASK_BYTECODE))
    return TALOS_RT_TIER_UNAVAILABLE;
  // Every continuation of the body runs on bytecode from its next activation;
  // the executor retires the native frame first (process_instance_execute).
  const auto &layout = *body->descriptor->frame_layout;
  std::vector<uint32_t> continuations(
      layout.continuations, layout.continuations + layout.continuation_count);
  std::sort(continuations.begin(), continuations.end());
  continuations.erase(std::unique(continuations.begin(), continuations.end()),
                      continuations.end());
  uint32_t slot = scheduled.aotActorSlot;
  if (slot == UINT32_MAX) {
    scheduled.bytecodeContinuations = std::move(continuations);
    return TALOS_RT_OK;
  }
  // A watched writer already publishes through its bytecode continuations
  // and restores its original ones when the watch ends: keep this actor on
  // bytecode then too.
  if (auto *observed = context->observedWriters.get()) {
    auto route = observed->netWriters.find(slot);
    if (route != observed->netWriters.end() &&
        route->second.token == scheduled.token)
      route->second.originalContinuations = continuations;
  }
  scheduled.bytecodeContinuations = std::move(continuations);
  // Plan code that drives the gate must stop running: the owners that run
  // it are those with rows on the roots this actor writes.
  if (!context->vpiGateDelays->planCode)
    return TALOS_RT_OK;
  std::vector<uint32_t> added;
  recordWrittenRoots(context, slot, added);
  for (uint32_t root : added)
    talos_rt_owner_revocation_root_changed_unlocked(context, root, "vpi-delay");
  talos_rt_owner_revocation_refresh_unlocked(context, "vpi-delay");
  return TALOS_RT_OK;
}

void talos_rt_vpi_gate_route_unlocked(talos_rt_context *context) {
  if (!context->vpiGateDelays || !context->vpiGateDelays->planCode ||
      !context->nativeSchedulePlan || context->nativeScheduleDeoptimized ||
      routesSingleActors(context))
    return;
  talos_rt_request_native_deopt_unlocked(context);
}

void talos_rt_vpi_gate_report_unlocked(const talos_rt_context *context) {
  if (!context || !context->vpiGateSites)
    return;
  bool planCode = false;
  for (uint64_t index = 0; index != context->vpiGateSiteCount; ++index)
    planCode |=
        (context->vpiGateSites[index * TALOS_RT_VPI_GATE_SITE_WORDS + 4] &
         TALOS_RT_VPI_GATE_SITE_PLAN_CODE) != 0;
  const char *route = !context->nativeSchedulePlan  ? "runtime"
                      : !planCode                   ? "pin"
                      : routesSingleActors(context) ? "per-owner"
                                                    : "deopt";
  const VPIGateDelayState *gates = context->vpiGateDelays.get();
  std::fprintf(stderr,
               "talos-vpi-gate-delays sites=%llu route=%s written=%zu "
               "moved_functions=%zu deoptimized=%d\n",
               static_cast<unsigned long long>(context->vpiGateSiteCount),
               route, gates ? gates->delays.size() : 0,
               gates ? gates->bytecodeFunctions.size() : 0,
               context->nativeScheduleDeoptimized ? 1 : 0);
}

talos_rt_status
talos_rt_vpi_gate_set_delays_unlocked(talos_rt_context *context,
                                      uint64_t codeUnit,
                                      const std::array<uint64_t, 3> &delays) {
  auto [first, last] = gateFunctions(context, codeUnit);
  if (first == last)
    return TALOS_RT_INVALID_ARGUMENT;
  if (!context->vpiGateDelays) {
    context->vpiGateDelays = std::make_unique<VPIGateDelayState>();
    context->vpiGateDelays->writtenSites.assign(context->vpiGateSiteCount, 0);
  }
  VPIGateDelayState &gates = *context->vpiGateDelays;
  gates.delays.insert_or_assign(codeUnit, delays);
  // The gate's outputs go through its inertial site from now on.
  for (uint64_t index = 0; index != context->vpiGateSiteCount; ++index) {
    const uint64_t *site =
        context->vpiGateSites + index * TALOS_RT_VPI_GATE_SITE_WORDS;
    if (site[2] != codeUnit)
      continue;
    gates.writtenSites[index] = 1;
    gates.planCode |= (site[4] & TALOS_RT_VPI_GATE_SITE_PLAN_CODE) != 0;
  }
  bool moved = false;
  for (const uint64_t *record = first; record != last;
       record += TALOS_RT_VPI_GATE_FUNCTION_WORDS) {
    auto function = static_cast<uint32_t>(record[1]);
    auto position = std::lower_bound(gates.bytecodeFunctions.begin(),
                                     gates.bytecodeFunctions.end(), function);
    if (position != gates.bytecodeFunctions.end() && *position == function)
      continue;
    gates.bytecodeFunctions.insert(position, function);
    moved = true;
  }
  if (moved)
    for (ScheduledProcess &scheduled : context->scheduledProcesses)
      if (scheduled.instance)
        if (talos_rt_status status =
                talos_rt_vpi_gate_bind_process_unlocked(context, scheduled);
            status != TALOS_RT_OK)
          return status;
  talos_rt_vpi_gate_route_unlocked(context);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_vpi_bind_gate_sites(
    talos_rt_context *context, const uint64_t *sites, uint64_t siteCount,
    const uint64_t *functions, uint64_t functionCount) {
  if (!context || !context->execution || !siteCount || !sites ||
      !functionCount || !functions ||
      siteCount > UINT64_MAX / TALOS_RT_VPI_GATE_SITE_WORDS ||
      functionCount > UINT64_MAX / TALOS_RT_VPI_GATE_FUNCTION_WORDS)
    return TALOS_RT_INVALID_ARGUMENT;
  // Sites are driver ranges inside the state, and function records are
  // ordered and name every gate a site belongs to, so vpi_put_delays can
  // trust a binary search.
  uint64_t stateBits = context->execution->state_bit_count;
  for (uint64_t index = 0; index != siteCount; ++index) {
    const uint64_t *site = sites + index * TALOS_RT_VPI_GATE_SITE_WORDS;
    if (site[1] == 0 || site[0] > stateBits || site[1] > stateBits - site[0] ||
        site[3] > UINT32_MAX || (site[4] & ~TALOS_RT_VPI_GATE_SITE_PLAN_CODE))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  for (uint64_t index = 0; index != functionCount; ++index) {
    const uint64_t *record =
        functions + index * TALOS_RT_VPI_GATE_FUNCTION_WORDS;
    const uint64_t *previous = record - TALOS_RT_VPI_GATE_FUNCTION_WORDS;
    if (record[1] > UINT32_MAX ||
        (index && std::make_pair(previous[0], previous[1]) >=
                      std::make_pair(record[0], record[1])))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  ContextTransaction transaction(context);
  ContextMutexLock lock(context);
  if (context->vpiGateSites)
    return TALOS_RT_INVALID_LIFECYCLE;
  context->vpiGateSites = sites;
  context->vpiGateSiteCount = siteCount;
  context->vpiGateFunctions = functions;
  context->vpiGateFunctionCount = functionCount;
  for (uint64_t index = 0; index != siteCount; ++index) {
    auto [first, last] =
        gateFunctions(context, sites[index * TALOS_RT_VPI_GATE_SITE_WORDS + 2]);
    if (first == last) {
      context->vpiGateSites = nullptr;
      context->vpiGateSiteCount = 0;
      context->vpiGateFunctions = nullptr;
      context->vpiGateFunctionCount = 0;
      return TALOS_RT_INVALID_ARGUMENT;
    }
  }
  return TALOS_RT_OK;
}
