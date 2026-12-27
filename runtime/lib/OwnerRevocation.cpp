//===- OwnerRevocation.cpp - Scoped owner transfer for full VPI -----------===//
//
// A write-capable eval plan runs each generated owner natively until an
// ingress invalidates one of its static roots. The compiler emits immutable
// owner/root rows; installation validates them once and builds the reverse
// index. Each ingress that marks a root dirty or watched, or that disturbs an
// unknown footprint, transfers exactly the owners whose rows it affects to
// their source route before the change is published, so the source route
// schedules every process the change sensitizes (IEEE 1800-2023 4.5,
// lrm-2023.txt:3797-3799; 9.4.2, lrm-2023.txt:14752-14753) for a put, force
// or release (38.34, lrm-2023.txt:73564-73570; 10.6.2, lrm-2023.txt:16462)
// and publishes each change of a watched writer (38.36.1,
// lrm-2023.txt:74046). Unrelated owners stay native. The generated coordinator
// reads only the two bitsets this file writes: a dispatch unit whose mixed bit
// is clear runs with no VPI test at all.
//
//===----------------------------------------------------------------------===//

#include "OwnerRevocation.h"
#include "ProcessContext.h"
#include "ProcessShared.h"
#include "RuntimeInternal.h"
#include "VPIGateDelays.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <numeric>

namespace {

bool validRow(const talos_rt_context *context,
              const talos_rt_native_owner_root &row, uint32_t ownerCount) {
  if (row.owner >= ownerCount || row.reserved != 0)
    return false;
  if (row.static_state == 0)
    return row.flags == TALOS_RT_STATIC_ROOT_UNSCOPED;
  return row.flags != 0 &&
         (row.flags &
          ~(TALOS_RT_STATIC_ROOT_READ | TALOS_RT_STATIC_ROOT_WRITE)) == 0 &&
         findNativeStaticState(context, row.static_state) != nullptr;
}

bool validTable(const talos_rt_context *context,
                const talos_rt_native_owner_revocation &table) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (table.size != sizeof(talos_rt_native_owner_revocation) ||
      table.reserved != 0 || !plan ||
      (plan->flags & TALOS_RT_NATIVE_SCHEDULE_EVAL) == 0 ||
      table.owner_count != plan->merged_fragment_count ||
      (table.root_count != 0) != (table.roots != nullptr) ||
      !table.unit_starts || !table.revoked || !table.mixed)
    return false;
  // Rows are strictly sorted by (owner, root): one row per pair, and an
  // UNSCOPED row (state zero) first in its owner's run.
  for (uint64_t index = 0; index != table.root_count; ++index) {
    const talos_rt_native_owner_root &row = table.roots[index];
    if (!validRow(context, row, table.owner_count))
      return false;
    if (index != 0) {
      const talos_rt_native_owner_root &previous = table.roots[index - 1];
      if (previous.owner > row.owner ||
          (previous.owner == row.owner &&
           previous.static_state >= row.static_state))
        return false;
    }
  }
  if (table.unit_starts[0] != 0)
    return false;
  for (uint32_t owner = 0; owner != table.owner_count; ++owner)
    if (table.unit_starts[owner + 1] < table.unit_starts[owner])
      return false;
  uint32_t unitRows = table.unit_starts[table.owner_count];
  if (unitRows != 0 && !table.units)
    return false;
  for (uint32_t index = 0; index != unitRows; ++index)
    if (table.units[index] >= table.unit_count)
      return false;
  // Every owner names at least the unit that dispatches it: without one,
  // revoking it could not take effect.
  for (uint32_t owner = 0; owner != table.owner_count; ++owner)
    if (table.unit_starts[owner + 1] == table.unit_starts[owner])
      return false;
  // The generated bitsets start clear: nothing is revoked before binding.
  for (uint32_t word = 0; word != (table.owner_count + 63) / 64; ++word)
    if (table.revoked[word])
      return false;
  for (uint32_t word = 0; word != (table.unit_count + 63) / 64; ++word)
    if (table.mixed[word])
      return false;
  return true;
}

bool rootDirty(const std::vector<uint64_t> &mask,
               const std::unordered_set<uint32_t> &sparse, uint32_t root) {
  uint64_t word = root / 64;
  return word < mask.size() ? (mask[word] & (uint64_t{1} << (root % 64))) != 0
                            : sparse.count(root) != 0;
}

// The disturbances that invalidate a root's owners: a pending runtime write
// the generated planes have not taken (dirty), a watched writer that must
// publish each change (IEEE 1800-2023 38.36.1, lrm-2023.txt:74046), or a
// writer moved to bytecode to drive a gate VPI gave delays (38.32,
// VPIGateDelays.cpp).
bool rootDisturbed(const talos_rt_context *context, uint32_t root) {
  return talos_rt_vpi_gate_root_written(context, root) ||
         (context->observedWriters &&
          context->observedWriters->rootUsers.count(root)) ||
         (context->nativeScheduleDirtyRootsPresent &&
          (rootDirty(context->nativeScheduleTransientDirtyMask,
                     context->nativeScheduleTransientDirtyRoots, root) ||
           rootDirty(context->nativeSchedulePersistentDirtyMask,
                     context->nativeSchedulePersistentDirtyRoots, root)));
}

// An owner with an incomplete source summary may touch any root. Any
// disturbance, or a live observation that needs every writer to publish,
// invalidates it.
bool unknownFootprintDisturbed(const talos_rt_context *context) {
  return context->nativeScheduleDirtyRootsPresent || context->observedWriters ||
         talos_rt_vpi_gate_unscoped_writer(context) ||
         context->vpiObservationDemand ||
         context->nativeScheduleExternalWritePending ||
         (context->nativeScopedWrite &&
          context->nativeScopedWrite->unscopedWritePending);
}

void setBit(uint64_t *words, uint32_t bit, bool value) {
  uint64_t mask = uint64_t{1} << (bit % 64);
  if (value)
    words[bit / 64] |= mask;
  else
    words[bit / 64] &= ~mask;
}

void setOwnerTransferred(talos_rt_context *context,
                         NativeOwnerRevocationState &state, uint32_t owner,
                         bool hold, const char *reason) {
  const talos_rt_native_owner_revocation &table = *state.table;
  if (hold && context->nativeRangeSync)
    context->nativeRangeSync->invalidate();
  setBit(table.revoked, owner, hold);
  state.transferredOwners += hold ? 1 : -1;
  for (uint32_t index = table.unit_starts[owner];
       index != table.unit_starts[owner + 1]; ++index) {
    uint32_t unit = table.units[index];
    uint32_t &unitHolds = state.unitHolds[unit];
    if (hold ? unitHolds++ == 0 : --unitHolds == 0)
      setBit(table.mixed, unit, hold);
  }
  ++(hold ? state.transfers : state.rejoins);
  if (!context->signalDiagnosticsEnabled)
    return;
  std::fprintf(
      stderr, "talos-owner-%s owner=%u reason=%s time=%" PRIu64 " units=",
      hold ? "transfer" : "rejoin", owner, reason, context->schedulerTime);
  for (uint32_t index = table.unit_starts[owner];
       index != table.unit_starts[owner + 1]; ++index)
    std::fprintf(stderr, "%s%u", index == table.unit_starts[owner] ? "" : ",",
                 table.units[index]);
  std::fputc('\n', stderr);
}

void adjustOwner(talos_rt_context *context, NativeOwnerRevocationState &state,
                 uint32_t owner, bool hold, const char *reason) {
  uint32_t group = state.ownerGroup[owner];
  uint32_t &holds = state.ownerHolds[group];
  if (hold ? holds++ != 0 : --holds != 0)
    return;
  if (state.groupHasStaging[group])
    return;
  // Writers can transfer between two Active activations. Keep them with the
  // runtime until the coordinator has committed what they staged before, even
  // if their last disturbance is removed in this slot: what they staged after
  // a return would overtake the runtime's updates (IEEE 1800-2023 4.6(b),
  // 10.4.2). A plan that hands its staging over needs neither.
  if (hold && state.groupWritesNBA[group] &&
      !context->nativeSchedulePlan->nba_hand_over &&
      (context->nativeScheduleCoordinatorRunning ||
       context->nativeScheduleCoordinatorYielded)) {
    state.groupHasStaging[group] = true;
    state.groupsWithStaging.push_back(group);
    context->vpiNBACapture |= kVPINBACaptureHolding;
  }
  for (uint32_t member = group; member != UINT32_MAX;
       member = state.nextGroupMember[member])
    setOwnerTransferred(context, state, member, hold, reason);
}

void buildNBAOwnerGroups(const talos_rt_context *context,
                         NativeOwnerRevocationState &state) {
  const auto &table = *state.table;
  auto &groups = state.ownerGroup;
  groups.resize(table.owner_count);
  std::iota(groups.begin(), groups.end(), 0);
  state.nextGroupMember.assign(table.owner_count, UINT32_MAX);
  state.groupHasStaging.assign(table.owner_count, false);
  state.groupWritesNBA.assign(table.owner_count, false);
  // An exclusive coordinator and the runtime drain separate queues. Keep
  // the writers of a shared NBA root on the same route so their updates
  // retain execution order (IEEE 1800-2023 4.6(b), 10.4.2,
  // lrm-2023.txt:3833 and 16255-16258).
  if (!context->nativeSchedulePlan->runtime_yield ||
      context->nativeScheduleNBARootCount == 0)
    return;
  auto representative = [&](uint32_t owner) {
    while (groups[owner] != owner) {
      groups[owner] = groups[groups[owner]];
      owner = groups[owner];
    }
    return owner;
  };
  std::unordered_map<uint32_t, uint32_t> firstWriter;
  for (uint32_t index = 0; index != context->nativeScheduleNBARootCount;
       ++index)
    firstWriter.try_emplace(context->nativeScheduleNBARoots[index].static_state,
                            UINT32_MAX);
  for (uint64_t index = 0; index != table.root_count; ++index) {
    const auto &row = table.roots[index];
    if (!(row.flags & TALOS_RT_STATIC_ROOT_WRITE))
      continue;
    auto writer = firstWriter.find(row.static_state);
    if (writer == firstWriter.end())
      continue;
    uint32_t &first = writer->second;
    if (first == UINT32_MAX) {
      first = row.owner;
      continue;
    }
    uint32_t lhs = representative(first), rhs = representative(row.owner);
    groups[std::max(lhs, rhs)] = std::min(lhs, rhs);
  }
  for (uint32_t owner = 0; owner != table.owner_count; ++owner) {
    uint32_t group = groups[owner] = representative(owner);
    if (group != owner) {
      state.nextGroupMember[owner] = state.nextGroupMember[group];
      state.nextGroupMember[group] = owner;
    }
  }
  for (const auto &[root, writer] : firstWriter)
    if (writer != UINT32_MAX) {
      state.nbaRootGroup.emplace(root, groups[writer]);
      state.groupWritesNBA[groups[writer]] = true;
    }
  state.groupsWithStaging.reserve(table.owner_count);
}

} // namespace

bool talos_rt_owner_revocation_has_staging_unlocked(
    const talos_rt_context *context) {
  const auto *state = context->nativeOwnerRevocation.get();
  return state && !state->groupsWithStaging.empty();
}

bool talos_rt_owner_revocation_holds_nba_unlocked(
    const talos_rt_context *context, uint32_t root) {
  const auto *state = context->nativeOwnerRevocation.get();
  if (!state || state->groupsWithStaging.empty())
    return false;
  auto group = state->nbaRootGroup.find(root);
  return group != state->nbaRootGroup.end() &&
         state->groupHasStaging[group->second];
}

void talos_rt_owner_revocation_release_nba_staging_unlocked(
    talos_rt_context *context) {
  auto *state = context->nativeOwnerRevocation.get();
  if (!state)
    return;
  for (uint32_t group : state->groupsWithStaging) {
    state->groupHasStaging[group] = false;
    if (state->ownerHolds[group] != 0)
      continue;
    for (uint32_t member = group; member != UINT32_MAX;
         member = state->nextGroupMember[member])
      setOwnerTransferred(context, *state, member, false, "nba-commit");
  }
  state->groupsWithStaging.clear();
}

void talos_rt_owner_revocation_root_changed_unlocked(talos_rt_context *context,
                                                     uint32_t root,
                                                     const char *reason) {
  NativeOwnerRevocationState *state =
      context ? context->nativeOwnerRevocation.get() : nullptr;
  if (!state || root == 0 || root >= state->rootHeld.size())
    return;
  bool disturbed = rootDisturbed(context, root);
  if (disturbed == static_cast<bool>(state->rootHeld[root]))
    return;
  state->rootHeld[root] = disturbed;
  for (uint32_t index = state->rootOwnerStarts[root];
       index != state->rootOwnerStarts[root + 1]; ++index)
    adjustOwner(context, *state, state->rootOwners[index], disturbed, reason);
}

void talos_rt_owner_revocation_refresh_unlocked(talos_rt_context *context,
                                                const char *reason) {
  NativeOwnerRevocationState *state =
      context ? context->nativeOwnerRevocation.get() : nullptr;
  if (!state)
    return;
  bool all = context->nativeScheduleDeoptimized;
  if (all != state->allHeld) {
    state->allHeld = all;
    for (uint32_t owner = 0; owner != state->table->owner_count; ++owner)
      adjustOwner(context, *state, owner, all, reason);
  }
  bool unknown = unknownFootprintDisturbed(context);
  if (unknown != state->unscopedHeld) {
    state->unscopedHeld = unknown;
    for (uint32_t owner : state->unscopedOwners)
      adjustOwner(context, *state, owner, unknown, reason);
  }
}

void talos_rt_owner_revocation_roots_cleared_unlocked(
    talos_rt_context *context, const std::vector<uint32_t> &roots,
    const char *reason) {
  for (uint32_t root : roots)
    talos_rt_owner_revocation_root_changed_unlocked(context, root, reason);
  talos_rt_owner_revocation_refresh_unlocked(context, reason);
}

void talos_rt_owner_revocation_release_unlocked(talos_rt_context *context) {
  NativeOwnerRevocationState *state =
      context ? context->nativeOwnerRevocation.get() : nullptr;
  if (!state)
    return;
  const talos_rt_native_owner_revocation &table = *state->table;
  std::fill(table.revoked, table.revoked + (table.owner_count + 63) / 64, 0);
  std::fill(table.mixed, table.mixed + (table.unit_count + 63) / 64, 0);
  context->nativeOwnerRevocation.reset();
}

void talos_rt_owner_revocation_report_unlocked(
    const talos_rt_context *context) {
  const NativeOwnerRevocationState *state =
      context ? context->nativeOwnerRevocation.get() : nullptr;
  if (!state)
    return;
  // Owners with an incomplete source summary (UNSCOPED rows) leave native
  // execution on any disturbance, not just one of their own roots.
  std::fprintf(stderr,
               "talos-owner-revocation owners=%u unscoped=%zu revoked=%u "
               "transfers=%" PRIu64 " rejoins=%" PRIu64 "\n",
               state->table->owner_count, state->unscopedOwners.size(),
               state->transferredOwners,
               state->transfers, state->rejoins);
}

extern "C" talos_rt_status talos_rt_v1_scheduler_bind_owner_revocation(
    talos_rt_context *context,
    const talos_rt_native_owner_revocation *revocation) {
  if (!context || !revocation)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (context->nativeOwnerRevocation)
      return TALOS_RT_INVALID_LIFECYCLE;
    if (!validTable(context, *revocation))
      return TALOS_RT_INVALID_DESIGN;
    auto state = std::make_unique<NativeOwnerRevocationState>();
    state->table = revocation;
    uint32_t maximumRoot = 0;
    for (uint64_t index = 0; index != revocation->root_count; ++index)
      maximumRoot =
          std::max(maximumRoot, revocation->roots[index].static_state);
    // Reverse index: the owners of each root, by counting sort.
    state->rootOwnerStarts.assign(uint64_t{maximumRoot} + 2, 0);
    for (uint64_t index = 0; index != revocation->root_count; ++index) {
      const talos_rt_native_owner_root &row = revocation->roots[index];
      if (row.static_state)
        ++state->rootOwnerStarts[row.static_state + 1];
      else
        state->unscopedOwners.push_back(row.owner);
    }
    for (uint32_t root = 0; root <= maximumRoot; ++root)
      state->rootOwnerStarts[root + 1] += state->rootOwnerStarts[root];
    state->rootOwners.resize(state->rootOwnerStarts.back());
    std::vector<uint32_t> next(state->rootOwnerStarts.begin(),
                               state->rootOwnerStarts.end() - 1);
    for (uint64_t index = 0; index != revocation->root_count; ++index) {
      const talos_rt_native_owner_root &row = revocation->roots[index];
      if (row.static_state)
        state->rootOwners[next[row.static_state]++] = row.owner;
    }
    state->rootHeld.assign(uint64_t{maximumRoot} + 1, 0);
    state->ownerHolds.assign(revocation->owner_count, 0);
    state->unitHolds.assign(revocation->unit_count, 0);
    buildNBAOwnerGroups(context, *state);
    context->nativeOwnerRevocation = std::move(state);
    // A disturbance that precedes binding transfers its owners now.
    for (uint32_t root = 1; root <= maximumRoot; ++root)
      talos_rt_owner_revocation_root_changed_unlocked(context, root, "bind");
    talos_rt_owner_revocation_refresh_unlocked(context, "bind");
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_ARGUMENT; }
}
