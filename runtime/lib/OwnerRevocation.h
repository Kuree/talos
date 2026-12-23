//===- OwnerRevocation.h - Scoped owner transfer for full VPI ---*- C++ -*-===//
#ifndef TALOS_RUNTIME_LIB_OWNERREVOCATION_H
#define TALOS_RUNTIME_LIB_OWNERREVOCATION_H

#include "talos/Runtime/Runtime.h"

#include <cstdint>
#include <vector>

// Reevaluate whether `root` is disturbed (dirty or watched) and transfer or
// release the owners with a row on it. Call after each change to the root's
// dirty or watched state, before the change is published.
void talos_rt_owner_revocation_root_changed_unlocked(talos_rt_context *context,
                                                     uint32_t root,
                                                     const char *reason);
// Reevaluate the plan-wide disturbances: deoptimization revokes every owner,
// and any disturbance revokes the owners with an unknown footprint.
void talos_rt_owner_revocation_refresh_unlocked(talos_rt_context *context,
                                                const char *reason);
// The roots in `roots` were just cleared together: release their owners,
// then the plan-wide disturbances.
void talos_rt_owner_revocation_roots_cleared_unlocked(
    talos_rt_context *context, const std::vector<uint32_t> &roots,
    const char *reason);
/// Whether an owner group still has NBA updates staged on its source route.
bool talos_rt_owner_revocation_has_staging_unlocked(
    const talos_rt_context *context);
// A private NBA group transferred before its generated prefix committed.
bool talos_rt_owner_revocation_holds_nba_unlocked(
    const talos_rt_context *context, uint32_t root);
void talos_rt_owner_revocation_release_nba_staging_unlocked(
    talos_rt_context *context);
// Unbind at plan release, clearing the generated bitsets for a later install.
void talos_rt_owner_revocation_release_unlocked(talos_rt_context *context);
// One summary line for the signal diagnostics report.
void talos_rt_owner_revocation_report_unlocked(const talos_rt_context *context);

#endif
