"""Require an effect declaration and review design accesses in the compute graph."""

import json
from pathlib import Path
import subprocess
import sys


sdk, source, build = map(Path, sys.argv[1:])
records = json.loads(
    subprocess.check_output(
        [
            str(sdk / "bin/llvm-tblgen"),
            "--dump-json",
            "-I", str(source / "include"),
            "-I", str(build / "include"),
            "-I", str(sdk / "include"),
            str(source / "include/talos/Dialect/Simulation/SimulationOps.td"),
        ]
    )
)

# A new operation must declare its effects. Check scheduler effects as
# well as design effects: a wait or queued update can name a signal without
# accessing its storage immediately. Custom getEffects needs review too.
# TableGen keeps the optional leading C++ global namespace qualifier.
resources = {
    "talos::sim::StorageResource",
    "talos::sim::NetResource",
    "talos::sim::SchedulerResource",
    "mlir::SideEffects::DefaultResource",
}
reviewed = {
    # Signal operands and switch controls in collectDirectEffects.
    "SimArgumentRefLoadOp", "SimArgumentRefStoreOp", "SimContinuousUpdateOp",
    "SimDriverDriveChangedOp", "SimDriverDriveDelayedNetOp", "SimDriverDriveInertialOp",
    "SimDriverDriveInertialPathOp", "SimDriverDriveInertialPathStrengthPairOp",
    "SimDriverDriveInertialStrengthPairOp", "SimDriverDriveOp", "SimDriverReadOp",
    "SimDynamicOverrideOp", "SimEventSnapshotRegisterOp", "SimMosDriveDelayedOp",
    "SimCovergroupCreateOp", "SimCovergroupTypeOptionReferenceOp",
    "SimCovergroupFormalReadOp", "SimNetCountDriversOp", "SimNetReadOp", "SimNetWriteOp", "SimOverrideOp",
    "SimPassSwitchControlDelayedOp", "SimPassSwitchControlOp", "SimPowerNBAOp",
    "SimPowerNBAViewOp", "SimProcessEventPendingOp", "SimRefCopyOp", "SimRefLoadOp",
    "SimRefStoreInertialPathOp", "SimRefStoreOp", "SimRefStoreProceduralPathOp",
    "SimReleaseOverrideOp", "SimSampledReadOp", "SimContainerNotifyOwnerOp",
    "SimTimeStepNotifyOp",
    # Subscriptions, queued updates and event-time callbacks.
    "SimCovergroupClockEventRegisterOp",
    "SimEventSnapshotMaskOp", "SimEventTriggerOp", "SimEventTriggeredOp",
    "SimManagedNBAEnqueueMaskedOp", "SimNBAEnqueueOp", "SimNetAttachDelayEvaluatorOp",
    "SimProceduralPathRegisterOp", "SimReferencePathNBAEnqueueOp", "SimSuspendAnyOp", "SimSuspendChangeOp",
    "SimSuspendClockSetOp", "SimSuspendEdgeIffOp", "SimSuspendEdgeOp",
    "SimSuspendEventOp", "SimSuspendEventOrderOp", "SimSuspendObserveOp",
    # Callee summaries, separate activations, and foreign calls.
    "SimCallOp", "SimClassDirectCallOp", "SimClassVirtualCallOp", "SimClassVirtualTaskCallOp",
    "SimDPICallOp", "SimSpawnOp", "SimTaskCallOp", "SimMonitorControlOp",
    # Dynamic targets. Keep the declared directions, with unknown roots.
    "SimDumpAllOp", "SimDumpControlOp", "SimDumpPortsControlOp",
    "SimCovergroupBlockEventFireOp", "SimEventSnapshotFlushOp",
    "SimSDFAnnotateOp", "SimSupplyControlOp", "SimSupplyReadOp",
    "SimSupplyStateSetOp", "SimVPIUserSystemTaskOp",
    # Scheduler bookkeeping, private objects, and waits without signal operands.
    "SimAggregateCreateEventsOp", "SimAssertionActionStateOp", "SimAssertionControlDynamicOp",
    "SimAssertionControlOp", "SimAssertionEnabledOp", "SimAssertionKillEpochOp",
    "SimClockOccurrenceConsumeOp", "SimClockedSampleReadOp", "SimClockedSampleUpdateOp",
    "SimClockingBlockEventOccurredOp", "SimClockingBlockEventPendingOp",
    "SimClockingOutputCurrentOp", "SimClockingOutputTrackOp",
    "SimControlDisableOp", "SimControlDisableSelectedOp", "SimCovergroupClockingSpawnOp",
    "SimDeferredEnqueueOp", "SimDeferredFlushOp", "SimDeferredMatureOp", "SimDeferredOnceOp",
    "SimDisableChildrenOp", "SimErrorOp", "SimEventCreateOp", "SimFatalOp", "SimFinishOp",
    "SimGCSafepointOp", "SimManagedNBAEnqueueOp", "SimManagedWatchOp", "SimMonitorCurrentOp",
    "SimMonitorEnabledOp", "SimMonitorRegisterOp", "SimMonitorSampledOp", "SimProceduralPathMarkActivationOp",
    "SimNoChangeUpdateOp", "SimObserverBindOp", "SimObserverManagedReadOp",
    "SimObserverReadsBeginOp", "SimPowerCancelNBAOp", "SimProcessControlOp", "SimProcessCurrentOp",
    "SimProcessRandomStateOp", "SimProcessSetRandomStateOp", "SimProcessStatusOp",
    "SimProgramExitOp", "SimProgramOwnedOp", "SimPublicationBatchBeginOp", "SimPublicationBatchEndOp",
    "SimSampledHistoryOp", "SimSchedulerCohortOp", "SimSemaphoreTryGetOp", "SimStochasticQueueOp",
    "SimStopOp", "SimSuspendAwaitOp", "SimSuspendChildrenOp", "SimSuspendDelayOp",
    "SimSuspendForeverOp", "SimSuspendJoinOp", "SimSuspendMailboxOp", "SimSuspendSemaphoreOp",
    "SimTerminationRequestedOp", "SimTimeNowOp", "SimWaitOrderFailedOp",
    # Automatic lifetime or custom effects confined to other resources.
    "SimRefAllocOp", "SimRefReleaseOwnerOp", "SimRandomSolveWideOp", "SimRecursiveExportBitstreamOp",
}


def all_traits(record):
    for ref in record.get("traits", []):
        trait = records[ref["def"]]
        yield trait
        yield from all_traits(trait)


errors = []
for name in records["!instanceof"]["Op"]:
    op = records[name]
    if records[op["opDialect"]["def"]]["name"] != "simulation":
        continue
    traits = list(all_traits(op))
    memory = [t for t in traits if t.get("trait") == "MemoryEffectOpInterface::Trait"]
    effects = [records[e["def"]] for t in memory for e in t.get("effects", [])]
    for key in ("arguments", "results"):
        for value, _ in op[key]["args"]:
            for decorator in records[value["def"]].get("decorators", []):
                effect = records[decorator["def"]]
                if "MemoryEffect" in effect["!superclasses"]:
                    effects.append(effect)
    recursive = any(t["!name"] == "RecursiveMemoryEffects" for t in traits)
    if not memory and not effects and not recursive:
        errors.append(f"{name} has no memory effect declaration")
    custom = any("effects" not in t for t in memory)
    if custom or any(e["resource"].removeprefix("::") in resources for e in effects):
        if name not in reviewed:
            errors.append(f"{name} needs a compute graph effect decision")
        reviewed.discard(name)
if reviewed:
    errors.append(f"stale compute graph effect decisions: {sorted(reviewed)}")
if errors:
    sys.exit("\n".join(errors))
