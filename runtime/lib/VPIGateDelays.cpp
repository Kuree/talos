//===- VPIGateDelays.cpp - Delays VPI gives gates without delays ---------===//
//
// IEEE 1800-2023 38.32 lets vpi_put_delays set the delays of a primitive. A
// gate without a delay specification has zero delays (28.16, lrm-2023.txt:
// 56479), and its generated code drives plainly: it has no delay cells, so a
// design VPI may write runs exactly as one it may not. (A gate whose
// terminals call subroutines keeps cells: VPI may give it delays during its
// own evaluation.) Its bytecode marks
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
// A value change callback runs after the change (38.36.1, lrm-2023.txt:74046);
// the runtime calls it at the publication, while the publishing code still
// runs. If generated code publishes a change and then reaches a site drive in
// the same activation, a callback on that change may give the site's gate
// delays before the drive. When a callback starts to watch such state, the
// bodies that publish it that way (their exposure records) move to bytecode
// as well, before they next run. Plan code needs no records: the watch hands
// the owners that write the watched state to their source processes.
//
//===----------------------------------------------------------------------===//

#include "VPIGateDelays.h"
#include "OwnerRevocation.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"

#include <algorithm>
#include <cstdio>
#include <memory>
#include <unordered_set>
#include <utility>
#include <vector>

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

// Whether `body` runs one of `functions`, the sorted bytecode functions of
// the gates VPI gave delays.
bool runsFunction(const talos_rt_process_instance_v1 *body,
                  const std::vector<uint32_t> &functions) {
  return body && body->descriptor && body->descriptor->design_bytecode &&
         std::binary_search(functions.begin(), functions.end(),
                            body->descriptor->design_bytecode->function);
}

// A process VPI moves to bytecode, prepared before anything is published.
struct ProcessMove {
  ScheduledProcess *scheduled = nullptr;
  // Every continuation of the body: each runs on bytecode from its next
  // activation, and the executor retires the native frame first
  // (process_instance_execute).
  std::vector<uint32_t> continuations;
  // A watched writer already publishes through its bytecode continuations
  // and restores its original ones when the watch ends: it keeps these then.
  std::vector<uint32_t> *watchOriginal = nullptr;
  std::vector<uint32_t> watchContinuations;
};

// Prepare the move of `scheduled` when its body runs one of `functions`.
talos_rt_status prepareMove(const talos_rt_context *context,
                            const std::vector<uint32_t> &functions,
                            ScheduledProcess &scheduled,
                            std::vector<ProcessMove> &moves) {
  const talos_rt_process_instance_v1 *body = processBody(context, scheduled);
  if (!runsFunction(body, functions))
    return TALOS_RT_OK;
  if (!(body->descriptor->available_tiers & TALOS_RT_TIER_MASK_BYTECODE))
    return TALOS_RT_TIER_UNAVAILABLE;
  ProcessMove move;
  move.scheduled = &scheduled;
  const auto &layout = *body->descriptor->frame_layout;
  move.continuations.assign(layout.continuations,
                            layout.continuations + layout.continuation_count);
  std::sort(move.continuations.begin(), move.continuations.end());
  move.continuations.erase(
      std::unique(move.continuations.begin(), move.continuations.end()),
      move.continuations.end());
  uint32_t slot = scheduled.aotActorSlot;
  if (auto *observed = context->observedWriters.get();
      observed && slot != UINT32_MAX) {
    auto route = observed->netWriters.find(slot);
    if (route != observed->netWriters.end() &&
        route->second.token == scheduled.token) {
      move.watchOriginal = &route->second.originalContinuations;
      move.watchContinuations = move.continuations;
    }
  }
  moves.push_back(std::move(move));
  return TALOS_RT_OK;
}

// Publish prepared moves without allocating.
void commitMoves(std::vector<ProcessMove> &moves) {
  for (ProcessMove &move : moves) {
    if (move.watchOriginal)
      move.watchOriginal->swap(move.watchContinuations);
    move.scheduled->bytecodeContinuations.swap(move.continuations);
  }
}

// Add to `roots` the roots a moved AOT actor writes, listing those it adds.
// Owners that run the actor, as their own or as a member they subsume, have a
// row on each such root.
void collectWrittenRoots(const talos_rt_context *context, uint32_t slot,
                         std::unordered_set<uint32_t> &roots,
                         std::vector<uint32_t> &added, bool &unscoped) {
  if (slot == UINT32_MAX)
    return;
  if (!context->nativeScheduleActorRoots ||
      slot >= context->nativeScheduleActorRootRanges.size()) {
    unscoped = true;
    return;
  }
  auto [first, end] = context->nativeScheduleActorRootRanges[slot];
  for (uint64_t index = first; index != end; ++index) {
    const talos_rt_static_actor_root &row =
        context->nativeScheduleActorRoots[index];
    if (row.flags & TALOS_RT_STATIC_ROOT_UNSCOPED)
      unscoped = true;
    else if ((row.flags & TALOS_RT_STATIC_ROOT_WRITE) &&
             roots.insert(row.static_state).second)
      added.push_back(row.static_state);
  }
}

// Plan code that drives a written gate must stop running: hand the owners
// that run the moved actors, those with rows on the roots they write, to
// their source routes.
void transferOwners(talos_rt_context *context,
                    const std::vector<uint32_t> &added) {
  for (uint32_t root : added)
    talos_rt_owner_revocation_root_changed_unlocked(context, root, "vpi-delay");
  talos_rt_owner_revocation_refresh_unlocked(context, "vpi-delay");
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

// The routes a delay write can take (talos_rt_vpi_gate_report_unlocked).
enum VPIGateRoute : uint8_t {
  kRouteRuntime = 1,
  kRoutePin = 2,
  kRoutePerOwner = 4,
  kRouteDeopt = 8,
};

// The route a delay write applied now takes, given whether plan code drives
// a written gate.
VPIGateRoute currentRoute(const talos_rt_context *context, bool planCode) {
  if (!context->nativeSchedulePlan || context->nativeScheduleDeoptimized)
    return kRouteRuntime;
  if (!planCode)
    return kRoutePin;
  return routesSingleActors(context) ? kRoutePerOwner : kRouteDeopt;
}

} // namespace

talos_rt_status talos_rt_vpi_gate_watch_unlocked(talos_rt_context *context,
                                                 uint64_t offset,
                                                 uint64_t width) {
  if (!context->vpiGateExposureCount || !width)
    return TALOS_RT_OK;
  if (offset > UINT64_MAX - width)
    return TALOS_RT_INVALID_ARGUMENT;
  // The records before the first that starts at or after the watch's end,
  // back to the last whose reach (the furthest end up to it) passes its
  // start, are those that can overlap it.
  constexpr uint64_t words = TALOS_RT_VPI_GATE_EXPOSURE_WORDS;
  const uint64_t *records = context->vpiGateExposures;
  uint64_t end = offset + width;
  uint64_t low = 0, high = context->vpiGateExposureCount;
  while (low != high) {
    uint64_t middle = low + (high - low) / 2;
    if (records[middle * words] < end)
      low = middle + 1;
    else
      high = middle;
  }
  std::unique_ptr<VPIGateDelayState> fresh;
  if (!context->vpiGateDelays) {
    fresh = std::make_unique<VPIGateDelayState>();
    fresh->writtenSites.assign(context->vpiGateSiteCount, 0);
  }
  VPIGateDelayState &gates = fresh ? *fresh : *context->vpiGateDelays;
  std::vector<uint32_t> functions = gates.bytecodeFunctions, added;
  for (uint64_t index = low; index-- != 0;) {
    const uint64_t *record = records + index * words;
    if (record[3] <= offset)
      break;
    if (record[0] + record[1] <= offset)
      continue;
    auto function = static_cast<uint32_t>(record[2]);
    auto position =
        std::lower_bound(functions.begin(), functions.end(), function);
    if (position != functions.end() && *position == function)
      continue;
    functions.insert(position, function);
    added.insert(std::lower_bound(added.begin(), added.end(), function),
                 function);
  }
  if (added.empty())
    return TALOS_RT_OK;
  std::vector<ProcessMove> moves;
  for (ScheduledProcess &scheduled : context->scheduledProcesses)
    if (scheduled.instance)
      if (talos_rt_status status =
              prepareMove(context, added, scheduled, moves);
          status != TALOS_RT_OK)
        return status;
  std::unordered_set<uint64_t> processes = gates.movedProcesses;
  for (const ProcessMove &move : moves)
    processes.insert(move.scheduled->token);
  // Publish without allocating.
  if (fresh)
    context->vpiGateDelays = std::move(fresh);
  gates.bytecodeFunctions.swap(functions);
  gates.movedProcesses.swap(processes);
  commitMoves(moves);
  return TALOS_RT_OK;
}

talos_rt_status
talos_rt_vpi_gate_bind_moved_process_unlocked(talos_rt_context *context,
                                              ScheduledProcess &scheduled) {
  VPIGateDelayState &gates = *context->vpiGateDelays;
  std::vector<ProcessMove> moves;
  if (talos_rt_status status =
          prepareMove(context, gates.bytecodeFunctions, scheduled, moves);
      status != TALOS_RT_OK || moves.empty())
    return status;
  std::vector<uint32_t> added;
  if (gates.planCode)
    collectWrittenRoots(context, scheduled.aotActorSlot, gates.writtenRoots,
                        added, gates.unscopedWriter);
  gates.movedProcesses.insert(scheduled.token);
  commitMoves(moves);
  if (gates.planCode)
    transferOwners(context, added);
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
  // The routes the delay writes took when they were applied; an unwritten
  // gate takes none, whatever code drives it. Whether the plan deoptimized,
  // for this or any other reason, is reported apart.
  const VPIGateDelayState *gates = context->vpiGateDelays.get();
  bool written = gates && !gates->delays.empty();
  char route[32] = "none";
  size_t length = 0;
  for (auto [bit, name] :
       {std::pair{kRouteRuntime, "runtime"}, std::pair{kRoutePin, "pin"},
        std::pair{kRoutePerOwner, "per-owner"},
        std::pair{kRouteDeopt, "deopt"}})
    if (written && (gates->routes & bit))
      length += std::snprintf(route + length, sizeof(route) - length, "%s%s",
                              length ? "+" : "", name);
  std::fprintf(stderr,
               "talos-vpi-gate-delays sites=%llu written=%zu route=%s "
               "moved_functions=%zu moved_processes=%zu site_stores=%llu "
               "deoptimized=%d unwritten_bytecode_stores=%llu\n",
               static_cast<unsigned long long>(context->vpiGateSiteCount),
               written ? gates->delays.size() : 0, route,
               gates ? gates->bytecodeFunctions.size() : 0,
               gates ? gates->movedProcesses.size() : 0,
               static_cast<unsigned long long>(written ? gates->siteStores : 0),
               context->nativeScheduleDeoptimized ? 1 : 0,
               static_cast<unsigned long long>(
                   context->signalDiagnostics.vpiGateUnwrittenBytecodeStores));
}

talos_rt_status
talos_rt_vpi_gate_set_delays_unlocked(talos_rt_context *context,
                                      uint64_t codeUnit,
                                      const std::array<uint64_t, 3> &delays) {
  auto [first, last] = gateFunctions(context, codeUnit);
  if (first == last)
    return TALOS_RT_INVALID_ARGUMENT;
  // Prepare the complete write before publishing any of it, so that a
  // failure (a body without bytecode, or an allocation) leaves every gate,
  // process and owner as it was.
  std::unique_ptr<VPIGateDelayState> fresh;
  if (!context->vpiGateDelays) {
    fresh = std::make_unique<VPIGateDelayState>();
    fresh->writtenSites.assign(context->vpiGateSiteCount, 0);
  }
  VPIGateDelayState &gates = fresh ? *fresh : *context->vpiGateDelays;
  std::vector<uint32_t> functions = gates.bytecodeFunctions;
  bool moved = false;
  for (const uint64_t *record = first; record != last;
       record += TALOS_RT_VPI_GATE_FUNCTION_WORDS) {
    auto function = static_cast<uint32_t>(record[1]);
    auto position =
        std::lower_bound(functions.begin(), functions.end(), function);
    if (position == functions.end() || *position != function) {
      functions.insert(position, function);
      moved = true;
    }
  }
  bool planCode = gates.planCode;
  for (uint64_t index = 0; index != context->vpiGateSiteCount; ++index) {
    const uint64_t *site =
        context->vpiGateSites + index * TALOS_RT_VPI_GATE_SITE_WORDS;
    if (site[2] == codeUnit)
      planCode |= (site[4] & TALOS_RT_VPI_GATE_SITE_PLAN_CODE) != 0;
  }
  // Moving a function moves every process whose body runs it. Once plan code
  // drives a written gate, the owners of every moved actor transfer, those
  // moved before included: this gate's functions may already be moved for
  // another gate that shares them and whose code the plan does not run.
  bool transfer = planCode && (moved || !gates.planCode);
  std::vector<ProcessMove> moves;
  std::unordered_set<uint64_t> processes;
  std::unordered_set<uint32_t> roots;
  std::vector<uint32_t> added;
  bool unscoped = gates.unscopedWriter;
  if (moved)
    processes = gates.movedProcesses;
  if (transfer)
    roots = gates.writtenRoots;
  if (moved || transfer)
    for (ScheduledProcess &scheduled : context->scheduledProcesses) {
      if (!scheduled.instance)
        continue;
      size_t before = moves.size();
      if (talos_rt_status status =
              prepareMove(context, functions, scheduled, moves);
          status != TALOS_RT_OK)
        return status;
      if (moves.size() == before)
        continue;
      if (moved)
        processes.insert(scheduled.token);
      if (transfer)
        collectWrittenRoots(context, scheduled.aotActorSlot, roots, added,
                            unscoped);
    }
  VPIGateRoute route = currentRoute(context, planCode);
  // Publish. Only the first store can fail, and it changes nothing then.
  gates.delays.insert_or_assign(codeUnit, delays);
  gates.routes |= route;
  if (fresh)
    context->vpiGateDelays = std::move(fresh);
  // The gate's outputs go through its inertial site from now on.
  for (uint64_t index = 0; index != context->vpiGateSiteCount; ++index)
    if (context->vpiGateSites[index * TALOS_RT_VPI_GATE_SITE_WORDS + 2] ==
        codeUnit)
      gates.writtenSites[index] = 1;
  gates.planCode = planCode;
  gates.bytecodeFunctions.swap(functions);
  if (moved)
    gates.movedProcesses.swap(processes);
  commitMoves(moves);
  if (transfer) {
    gates.writtenRoots.swap(roots);
    gates.unscopedWriter = unscoped;
    transferOwners(context, added);
  }
  talos_rt_vpi_gate_route_unlocked(context);
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_vpi_bind_gate_sites(
    talos_rt_context *context, const uint64_t *sites, uint64_t siteCount,
    const uint64_t *functions, uint64_t functionCount,
    const uint64_t *exposures, uint64_t exposureCount) {
  if (!context || !context->execution || !siteCount || !sites ||
      !functionCount || !functions || (exposureCount && !exposures) ||
      siteCount > UINT64_MAX / TALOS_RT_VPI_GATE_SITE_WORDS ||
      functionCount > UINT64_MAX / TALOS_RT_VPI_GATE_FUNCTION_WORDS ||
      exposureCount > UINT64_MAX / TALOS_RT_VPI_GATE_EXPOSURE_WORDS)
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
    if (record[1] > UINT32_MAX)
      return TALOS_RT_INVALID_ARGUMENT;
    if (index == 0)
      continue;
    const uint64_t *previous = record - TALOS_RT_VPI_GATE_FUNCTION_WORDS;
    if (std::make_pair(previous[0], previous[1]) >=
        std::make_pair(record[0], record[1]))
      return TALOS_RT_INVALID_ARGUMENT;
  }
  // Exposures are nonempty state ranges in offset order, each carrying the
  // furthest end so far, which the watch search relies on.
  uint64_t reach = 0;
  for (uint64_t index = 0; index != exposureCount; ++index) {
    const uint64_t *record =
        exposures + index * TALOS_RT_VPI_GATE_EXPOSURE_WORDS;
    if (record[1] == 0 || record[0] > stateBits ||
        record[1] > stateBits - record[0] || record[2] > UINT32_MAX ||
        (index && record[0] < record[-TALOS_RT_VPI_GATE_EXPOSURE_WORDS]))
      return TALOS_RT_INVALID_ARGUMENT;
    reach = std::max(reach, record[0] + record[1]);
    if (record[3] != reach)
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
  context->vpiGateExposures = exposures;
  context->vpiGateExposureCount = exposureCount;
  return TALOS_RT_OK;
}
