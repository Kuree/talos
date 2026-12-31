//===- NativeDialect.h - Native backend metadata ---------------*- C++ -*-===//

#ifndef TALOS_DIALECT_NATIVE_NATIVEDIALECT_H
#define TALOS_DIALECT_NATIVE_NATIVEDIALECT_H

#include "talos/Dialect/DiscardableAttributes.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Dialect.h"
#include "mlir/IR/DialectImplementation.h"

// The dialect's attribute helpers name its attribute classes.
#define GET_ATTRDEF_CLASSES
#include "talos/Dialect/Native/NativeAttrs.h.inc"

#include "talos/Dialect/Native/NativeDialect.h.inc"

namespace talos::native {

using OptimizationLevel = NativeDialect::OptimizationLevelAttrHelper;
using MaxStateDomainFunctions =
    NativeDialect::MaxStateDomainFunctionsAttrHelper;
using DisableTwoStateSpecialization =
    NativeDialect::DisableTwoStateSpecializationAttrHelper;
using TwoState = NativeDialect::TwoStateAttrHelper;
using SampledPlacement = NativeDialect::SampledPlacementAttrHelper;
using DebugTiming = NativeDialect::DebugTimingAttrHelper;
using FallbackReport = NativeDialect::FallbackReportAttrHelper;
using ExplainScheduler = NativeDialect::ExplainSchedulerAttrHelper;
using CheckWakeups = NativeDialect::CheckWakeupsAttrHelper;
using ProcessesMaterialized = NativeDialect::ProcessesMaterializedAttrHelper;
using ClosedExecutable = NativeDialect::ClosedExecutableAttrHelper;
using RuntimeEntry = NativeDialect::RuntimeEntryAttrHelper;
using StartupStateSync = NativeDialect::StartupStateSyncAttrHelper;
using StartupResolveInitialDrivers =
    NativeDialect::StartupResolveInitialDriversAttrHelper;
using StartupVpi = NativeDialect::StartupVpiAttrHelper;
using ReadableEvalState = NativeDialect::ReadableEvalStateAttrHelper;
using NoVPIApplication = NativeDialect::NoVpiApplicationAttrHelper;
using Partition = NativeDialect::PartitionAttrHelper;
using PartitionManifest = NativeDialect::PartitionManifestAttrHelper;
using PartitionManifests = NativeDialect::PartitionManifestsAttrHelper;
using ElementDefaults = NativeDialect::ElementDefaultsAttrHelper;
using ElementReals = NativeDialect::ElementRealsAttrHelper;
using PhysicalPartitionManifest =
    NativeDialect::PhysicalPartitionManifestAttrHelper;
using Frame = NativeDialect::FrameAttrHelper;
using FrameInputs = NativeDialect::FrameInputsAttrHelper;
using FrameCheckpoint = NativeDialect::FrameCheckpointAttrHelper;
using EntryKind = NativeDialect::EntryKindAttrHelper;
using ScratchSize = NativeDialect::ScratchSizeAttrHelper;
using ObserverWidth = NativeDialect::ObserverWidthAttrHelper;
using ObserverFourState = NativeDialect::ObserverFourStateAttrHelper;
using SpawnCaptureOffsets = NativeDialect::SpawnCaptureOffsetsAttrHelper;
using SpawnCaptureSize = NativeDialect::SpawnCaptureSizeAttrHelper;
using VirtualOwner = NativeDialect::VirtualOwnerAttrHelper;
using InitializationScope = NativeDialect::InitializationScopeAttrHelper;
using MethodArgumentSizes = NativeDialect::MethodArgumentSizesAttrHelper;
using MethodArgumentRoots = NativeDialect::MethodArgumentRootsAttrHelper;
using MethodVtablePath = NativeDialect::MethodVtablePathAttrHelper;
using SynchronousTaskBody = NativeDialect::SynchronousTaskBodyAttrHelper;
using SynchronousTaskCall = NativeDialect::SynchronousTaskCallAttrHelper;
using TableWait = NativeDialect::TableWaitAttrHelper;
using Unmanaged = NativeDialect::UnmanagedAttrHelper;
using SharedCallback = NativeDialect::SharedCallbackAttrHelper;
using RuntimePublicationCertified =
    NativeDialect::RuntimePublicationCertifiedAttrHelper;
using RankedSignalWriter = NativeDialect::RankedSignalWriterAttrHelper;
using OwnerReleaseInstrumented =
    NativeDialect::OwnerReleaseInstrumentedAttrHelper;
using BytecodeOwnerRelease = NativeDialect::BytecodeOwnerReleaseAttrHelper;
using DriverId = NativeDialect::DriverIdAttrHelper;
using DriverLow = NativeDialect::DriverLowAttrHelper;
using NetId = NativeDialect::NetIdAttrHelper;
using ExactDriverRange = NativeDialect::ExactDriverRangeAttrHelper;
using WholeDriver = NativeDialect::WholeDriverAttrHelper;
using MirrorContribution = NativeDialect::MirrorContributionAttrHelper;
using GuardedBulkDrive = NativeDialect::GuardedBulkDriveAttrHelper;
using CleanBulkDrive = NativeDialect::CleanBulkDriveAttrHelper;
using BulkCopySourceAssumeClean =
    NativeDialect::BulkCopySourceAssumeCleanAttrHelper;
using GuardedRefStore = NativeDialect::GuardedRefStoreAttrHelper;
using StateBasesPerIteration = NativeDialect::StateBasesPerIterationAttrHelper;
using PrivateClassField = NativeDialect::PrivateClassFieldAttrHelper;
using PrivateQueue = NativeDialect::PrivateQueueAttrHelper;
using ManagedRootActivationPrologue =
    NativeDialect::ManagedRootActivationPrologueAttrHelper;
using TransferredReferences = NativeDialect::TransferredReferencesAttrHelper;
using NoTransitionRoots = NativeDialect::NoTransitionRootsAttrHelper;
using UnreportedStoreRoots = NativeDialect::UnreportedStoreRootsAttrHelper;
using StringGlobal = NativeDialect::StringGlobalAttrHelper;
using SdfTableGlobal = NativeDialect::SdfTableGlobalAttrHelper;
using SdfTableBytes = NativeDialect::SdfTableBytesAttrHelper;
using ScanPrefixGlobal = NativeDialect::ScanPrefixGlobalAttrHelper;
using FileScanPrefixGlobal = NativeDialect::FileScanPrefixGlobalAttrHelper;
using AggregateMemberTable = NativeDialect::AggregateMemberTableAttrHelper;
using AggregateBitstreamPlanGlobal =
    NativeDialect::AggregateBitstreamPlanGlobalAttrHelper;
using ContainerPatternPlanGlobal =
    NativeDialect::ContainerPatternPlanGlobalAttrHelper;
using BoxTypeId = NativeDialect::BoxTypeIdAttrHelper;
using VpiLocalId = NativeDialect::VpiLocalIdAttrHelper;
using VpiCallId = NativeDialect::VpiCallIdAttrHelper;
using ContainerPatternPlanSize =
    NativeDialect::ContainerPatternPlanSizeAttrHelper;

using discardable::get;
using discardable::has;
using discardable::mark;
using discardable::named;
using discardable::remove;
using discardable::set;

} // namespace talos::native

#endif // TALOS_DIALECT_NATIVE_NATIVEDIALECT_H
