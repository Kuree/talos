//===- SimulationDialect.h - Executable simulation dialect -----*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_H

#include "talos/Dialect/DiscardableAttributes.h"

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Dialect.h"

// The dialect's attribute helpers name its attribute and type classes.
#include "talos/Dialect/Simulation/SimulationAttrs.h"

#include "talos/Dialect/Simulation/SimulationDialect.h.inc"

/// Typed handles of the declared `simulation.*` attributes, for use with
/// `sim::get`, `set`, `has`, `mark`, `remove` and `named`.
namespace talos::sim::metadata {

using AssocReadSite = TalosSimulationDialect::AssocReadSiteAttrHelper;
using IntegerRange = TalosSimulationDialect::IntegerRangeAttrHelper;
using ResultRanges = TalosSimulationDialect::ResultRangesAttrHelper;
using ResultExprs = TalosSimulationDialect::ResultExprsAttrHelper;
using KnownLogicResult = TalosSimulationDialect::KnownLogicResultAttrHelper;
using GCPolled = TalosSimulationDialect::GcPolledAttrHelper;
using SnapshotPublications =
    TalosSimulationDialect::SnapshotPublicationsAttrHelper;
using TransitionObservable =
    TalosSimulationDialect::TransitionObservableAttrHelper;
using InlineLegalityCache = TalosSimulationDialect::InlineLegalityAttrHelper;
using NoNegativeTimingChecks =
    TalosSimulationDialect::NoNegativeTimingChecksAttrHelper;
using PulseRejectPercent = TalosSimulationDialect::PulseRejectPercentAttrHelper;
using PulseErrorPercent = TalosSimulationDialect::PulseErrorPercentAttrHelper;
using PulseOnDetect = TalosSimulationDialect::PulseOnDetectAttrHelper;
using PulseShowCancelled = TalosSimulationDialect::PulseShowCancelledAttrHelper;
using ConstraintMode = TalosSimulationDialect::ConstraintModeAttrHelper;
using ConstraintModeBlock =
    TalosSimulationDialect::ConstraintModeBlockAttrHelper;
using ConstraintModeField =
    TalosSimulationDialect::ConstraintModeFieldAttrHelper;
using ConstraintModeStaticStorage =
    TalosSimulationDialect::ConstraintModeStaticStorageAttrHelper;
using ConstraintModeStaticStorages =
    TalosSimulationDialect::ConstraintModeStaticStoragesAttrHelper;
using ObjectRandomDispatchClasses =
    TalosSimulationDialect::ObjectRandomDispatchClassesAttrHelper;
using RandMode = TalosSimulationDialect::RandModeAttrHelper;
using RandModeAncestorMask =
    TalosSimulationDialect::RandModeAncestorMaskAttrHelper;
using RandModeArrayField = TalosSimulationDialect::RandModeArrayFieldAttrHelper;
using RandModeArrayStorage =
    TalosSimulationDialect::RandModeArrayStorageAttrHelper;
using RandModeArrayType = TalosSimulationDialect::RandModeArrayTypeAttrHelper;
using RandModeFamilyMask = TalosSimulationDialect::RandModeFamilyMaskAttrHelper;
using RandModeProperty = TalosSimulationDialect::RandModePropertyAttrHelper;
using RandModeSelectionMask =
    TalosSimulationDialect::RandModeSelectionMaskAttrHelper;
using RandModeStaticDispatch =
    TalosSimulationDialect::RandModeStaticDispatchAttrHelper;
using RandModeStaticStorage =
    TalosSimulationDialect::RandModeStaticStorageAttrHelper;
using RandModeStructDepth =
    TalosSimulationDialect::RandModeStructDepthAttrHelper;
using RandModeStructElementFields =
    TalosSimulationDialect::RandModeStructElementFieldsAttrHelper;
using RandomArithmeticLogical =
    TalosSimulationDialect::RandomArithmeticLogicalAttrHelper;
using RandomArithmeticNode =
    TalosSimulationDialect::RandomArithmeticNodeAttrHelper;
using RandomArithmeticOperand =
    TalosSimulationDialect::RandomArithmeticOperandAttrHelper;
using RandomArithmeticPlane =
    TalosSimulationDialect::RandomArithmeticPlaneAttrHelper;
using RandomObjectIndex = TalosSimulationDialect::RandomObjectIndexAttrHelper;
using RandomObjectIndexBit =
    TalosSimulationDialect::RandomObjectIndexBitAttrHelper;
using RandomObjectRead = TalosSimulationDialect::RandomObjectReadAttrHelper;
using RandomExcludedContainers =
    TalosSimulationDialect::RandomExcludedContainersAttrHelper;
using RandomSequenceMatch =
    TalosSimulationDialect::RandomSequenceMatchAttrHelper;
using RandomArrayElementWidth =
    TalosSimulationDialect::RandomArrayElementWidthAttrHelper;
using RandomArrayModeField =
    TalosSimulationDialect::RandomArrayModeFieldAttrHelper;
using RandomConstraintBlock =
    TalosSimulationDialect::RandomConstraintBlockAttrHelper;
using RandomConstraintCount =
    TalosSimulationDialect::RandomConstraintCountAttrHelper;
using RandomContainerProperties =
    TalosSimulationDialect::RandomContainerPropertiesAttrHelper;
using RandomElementPlanContainer =
    TalosSimulationDialect::RandomElementPlanContainerAttrHelper;
using RandomElementPlanDimensions =
    TalosSimulationDialect::RandomElementPlanDimensionsAttrHelper;
using RandomClassElementPlan =
    TalosSimulationDialect::RandomClassElementPlanAttrHelper;
using RandomElementPlanSize =
    TalosSimulationDialect::RandomElementPlanSizeAttrHelper;
using RandomCycleKeyField =
    TalosSimulationDialect::RandomCycleKeyFieldAttrHelper;
using RandomCyclePositionField =
    TalosSimulationDialect::RandomCyclePositionFieldAttrHelper;
using RandomEvaluationError =
    TalosSimulationDialect::RandomEvaluationErrorAttrHelper;
using RandomEvaluationInputs =
    TalosSimulationDialect::RandomEvaluationInputsAttrHelper;
using RandomFixedConstraintModes =
    TalosSimulationDialect::RandomFixedConstraintModesAttrHelper;
using RandomFixedPropertyModes =
    TalosSimulationDialect::RandomFixedPropertyModesAttrHelper;
using RandomFunctionCaseCondition =
    TalosSimulationDialect::RandomFunctionCaseConditionAttrHelper;
using RandomFunctionConditional =
    TalosSimulationDialect::RandomFunctionConditionalAttrHelper;
using RandomFunctionExpression =
    TalosSimulationDialect::RandomFunctionExpressionAttrHelper;
using RandomFunctionOrder =
    TalosSimulationDialect::RandomFunctionOrderAttrHelper;
using RandomFunctionState =
    TalosSimulationDialect::RandomFunctionStateAttrHelper;
using RandomNativeFunction =
    TalosSimulationDialect::RandomNativeFunctionAttrHelper;
using RandomGuardInputs = TalosSimulationDialect::RandomGuardInputsAttrHelper;
using RandomIncrementField =
    TalosSimulationDialect::RandomIncrementFieldAttrHelper;
using RandomModeField = TalosSimulationDialect::RandomModeFieldAttrHelper;
using RandomModeIndex = TalosSimulationDialect::RandomModeIndexAttrHelper;
using RandomNestedConstraintModes =
    TalosSimulationDialect::RandomNestedConstraintModesAttrHelper;
using RandomNestedHooks = TalosSimulationDialect::RandomNestedHooksAttrHelper;
using RandomNestedStateConcreteType =
    TalosSimulationDialect::RandomNestedStateConcreteTypeAttrHelper;
using RandomNestedStateElement =
    TalosSimulationDialect::RandomNestedStateElementAttrHelper;
using RandomNestedStateField =
    TalosSimulationDialect::RandomNestedStateFieldAttrHelper;
using RandomNestedStatePath =
    TalosSimulationDialect::RandomNestedStatePathAttrHelper;
using RandomNestedStateStorageType =
    TalosSimulationDialect::RandomNestedStateStorageTypeAttrHelper;
using RandomObjectEdge = TalosSimulationDialect::RandomObjectEdgeAttrHelper;
using EmbeddedCovergroup = TalosSimulationDialect::EmbeddedCovergroupAttrHelper;
using CheckerProcedure = TalosSimulationDialect::CheckerProcedureAttrHelper;
using RandomPostHook = TalosSimulationDialect::RandomPostHookAttrHelper;
using RandomPreHook = TalosSimulationDialect::RandomPreHookAttrHelper;
using RandomPriorityArguments =
    TalosSimulationDialect::RandomPriorityArgumentsAttrHelper;
using RandomPriorityCondition =
    TalosSimulationDialect::RandomPriorityConditionAttrHelper;
using RandomPriorityContexts =
    TalosSimulationDialect::RandomPriorityContextsAttrHelper;
using RandomPriorityPaths =
    TalosSimulationDialect::RandomPriorityPathsAttrHelper;
using RandomPriorityInputs =
    TalosSimulationDialect::RandomPriorityInputsAttrHelper;
using RandomProperties = TalosSimulationDialect::RandomPropertiesAttrHelper;
using RandomRealFinite = TalosSimulationDialect::RandomRealFiniteAttrHelper;
using RandomReceiverIndex =
    TalosSimulationDialect::RandomReceiverIndexAttrHelper;
using RandomRecursiveAliasGuards =
    TalosSimulationDialect::RandomRecursiveAliasGuardsAttrHelper;
using RandomStateField = TalosSimulationDialect::RandomStateFieldAttrHelper;
using RandomStructMembers =
    TalosSimulationDialect::RandomStructMembersAttrHelper;
using RandomTotalWidth = TalosSimulationDialect::RandomTotalWidthAttrHelper;
using RandomVariable = TalosSimulationDialect::RandomVariableAttrHelper;
using RandomVariableBitOffset =
    TalosSimulationDialect::RandomVariableBitOffsetAttrHelper;
using RandomVariableKind = TalosSimulationDialect::RandomVariableKindAttrHelper;
using RandomVariableSigned =
    TalosSimulationDialect::RandomVariableSignedAttrHelper;
using Randomize = TalosSimulationDialect::RandomizeAttrHelper;
using RandomizeCheckerOnly =
    TalosSimulationDialect::RandomizeCheckerOnlyAttrHelper;
using RandomizeConstraintTemplate =
    TalosSimulationDialect::RandomizeConstraintTemplateAttrHelper;
using RandomizeDispatch = TalosSimulationDialect::RandomizeDispatchAttrHelper;
using RandomizeExplicitProperties =
    TalosSimulationDialect::RandomizeExplicitPropertiesAttrHelper;
using RandomizeHelper = TalosSimulationDialect::RandomizeHelperAttrHelper;
using RandomizeHelperCaptures =
    TalosSimulationDialect::RandomizeHelperCapturesAttrHelper;
using RandomizeHelperReadCaptures =
    TalosSimulationDialect::RandomizeHelperReadCapturesAttrHelper;
using RandomizeHelperReceiver =
    TalosSimulationDialect::RandomizeHelperReceiverAttrHelper;
using RandomizeNestedDispatch =
    TalosSimulationDialect::RandomizeNestedDispatchAttrHelper;
using RandomizeNestedDispatchField =
    TalosSimulationDialect::RandomizeNestedDispatchFieldAttrHelper;
using RandomizeNestedDispatchPath =
    TalosSimulationDialect::RandomizeNestedDispatchPathAttrHelper;
using RandomizeNestedDispatchSelectionPath =
    TalosSimulationDialect::RandomizeNestedDispatchSelectionPathAttrHelper;
using RandomizeNestedDispatchStorageType =
    TalosSimulationDialect::RandomizeNestedDispatchStorageTypeAttrHelper;
using RandomizeNestedPlans =
    TalosSimulationDialect::RandomizeNestedPlansAttrHelper;
using RandomizePlanClass = TalosSimulationDialect::RandomizePlanClassAttrHelper;
using RandomizeScope = TalosSimulationDialect::RandomizeScopeAttrHelper;
using StaticConstraintStorage =
    TalosSimulationDialect::StaticConstraintStorageAttrHelper;
using StaticRandomArrayModeStorage =
    TalosSimulationDialect::StaticRandomArrayModeStorageAttrHelper;
using StaticRandomModeStorage =
    TalosSimulationDialect::StaticRandomModeStorageAttrHelper;
using AssertionActionControlled =
    TalosSimulationDialect::AssertionActionControlledAttrHelper;
/// Pass actions of this assertion can be off for vacuous passes only (20.11).
using AssertionVacuityControlled =
    TalosSimulationDialect::AssertionVacuityControlledAttrHelper;
using AssertionControlAction =
    TalosSimulationDialect::AssertionControlActionAttrHelper;
using AssertionControlActionArgument =
    TalosSimulationDialect::AssertionControlActionArgumentAttrHelper;
using AssertionControlAssertionTypes =
    TalosSimulationDialect::AssertionControlAssertionTypesAttrHelper;
using AssertionControlAssertionTypesArgument =
    TalosSimulationDialect::AssertionControlAssertionTypesArgumentAttrHelper;
using AssertionControlDepths =
    TalosSimulationDialect::AssertionControlDepthsAttrHelper;
using AssertionControlDirectiveTypes =
    TalosSimulationDialect::AssertionControlDirectiveTypesAttrHelper;
using AssertionControlDirectiveTypesArgument =
    TalosSimulationDialect::AssertionControlDirectiveTypesArgumentAttrHelper;
using AssertionControlIds =
    TalosSimulationDialect::AssertionControlIdsAttrHelper;
using AssertionControlLevelsArgument =
    TalosSimulationDialect::AssertionControlLevelsArgumentAttrHelper;
using AssertionControlTargetId =
    TalosSimulationDialect::AssertionControlTargetIdAttrHelper;
using AssertionControlled =
    TalosSimulationDialect::AssertionControlledAttrHelper;
using AssertionKillControlled =
    TalosSimulationDialect::AssertionKillControlledAttrHelper;
using AssertionLocalTypes =
    TalosSimulationDialect::AssertionLocalTypesAttrHelper;
using AssertionPath = TalosSimulationDialect::AssertionPathAttrHelper;
using AssertionTargetId = TalosSimulationDialect::AssertionTargetIdAttrHelper;
using AsynchronousPropertyAbort =
    TalosSimulationDialect::AsynchronousPropertyAbortAttrHelper;
using BoundedAntecedentHorizon =
    TalosSimulationDialect::BoundedAntecedentHorizonAttrHelper;
using BranchingAntecedentAlternatives =
    TalosSimulationDialect::BranchingAntecedentAlternativesAttrHelper;
using BranchingAntecedentBackedge =
    TalosSimulationDialect::BranchingAntecedentBackedgeAttrHelper;
using BranchingAntecedentChannel =
    TalosSimulationDialect::BranchingAntecedentChannelAttrHelper;
using BranchingAntecedentConsequentEosStrength =
    TalosSimulationDialect::BranchingAntecedentConsequentEosStrengthAttrHelper;
using BranchingAntecedentConsequentTrigger =
    TalosSimulationDialect::BranchingAntecedentConsequentTriggerAttrHelper;
using BranchingAntecedentEosCoalescer =
    TalosSimulationDialect::BranchingAntecedentEosCoalescerAttrHelper;
using BranchingAntecedentEosReport =
    TalosSimulationDialect::BranchingAntecedentEosReportAttrHelper;
using BranchingAntecedentEosResult =
    TalosSimulationDialect::BranchingAntecedentEosResultAttrHelper;
using BranchingAntecedentEosSourceAge =
    TalosSimulationDialect::BranchingAntecedentEosSourceAgeAttrHelper;
using BranchingAntecedentExistentialFailure =
    TalosSimulationDialect::BranchingAntecedentExistentialFailureAttrHelper;
using BranchingAntecedentExistentialSuccess =
    TalosSimulationDialect::BranchingAntecedentExistentialSuccessAttrHelper;
using BranchingAntecedentMatchChannels =
    TalosSimulationDialect::BranchingAntecedentMatchChannelsAttrHelper;
using BranchingAntecedentMatchedHistory =
    TalosSimulationDialect::BranchingAntecedentMatchedHistoryAttrHelper;
using BranchingAntecedentMonitor =
    TalosSimulationDialect::BranchingAntecedentMonitorAttrHelper;
using BranchingAntecedentResultCancel =
    TalosSimulationDialect::BranchingAntecedentResultCancelAttrHelper;
using BranchingAntecedentResultCoalescer =
    TalosSimulationDialect::BranchingAntecedentResultCoalescerAttrHelper;
using BranchingAntecedentResultHorizon =
    TalosSimulationDialect::BranchingAntecedentResultHorizonAttrHelper;
using BranchingAntecedentUniversalFailure =
    TalosSimulationDialect::BranchingAntecedentUniversalFailureAttrHelper;
using BranchingAntecedentUniversalSuccess =
    TalosSimulationDialect::BranchingAntecedentUniversalSuccessAttrHelper;
using BranchingAntecedentVacuity =
    TalosSimulationDialect::BranchingAntecedentVacuityAttrHelper;
using BranchingConsequentAlternative =
    TalosSimulationDialect::BranchingConsequentAlternativeAttrHelper;
using BranchingConsequentAlternativeCancel =
    TalosSimulationDialect::BranchingConsequentAlternativeCancelAttrHelper;
using BranchingConsequentAlternatives =
    TalosSimulationDialect::BranchingConsequentAlternativesAttrHelper;
using BranchingConsequentBackedge =
    TalosSimulationDialect::BranchingConsequentBackedgeAttrHelper;
using BranchingConsequentEosCoalescer =
    TalosSimulationDialect::BranchingConsequentEosCoalescerAttrHelper;
using BranchingConsequentIntrinsicEosStrength =
    TalosSimulationDialect::BranchingConsequentIntrinsicEosStrengthAttrHelper;
using BranchingConsequentMonitor =
    TalosSimulationDialect::BranchingConsequentMonitorAttrHelper;
using BranchingConsequentNonoverlapped =
    TalosSimulationDialect::BranchingConsequentNonoverlappedAttrHelper;
using BranchingConsequentTrigger =
    TalosSimulationDialect::BranchingConsequentTriggerAttrHelper;
using BranchingSequenceAlternatives =
    TalosSimulationDialect::BranchingSequenceAlternativesAttrHelper;
using BranchingSequenceMonitor =
    TalosSimulationDialect::BranchingSequenceMonitorAttrHelper;
using ClockingEventMonitor =
    TalosSimulationDialect::ClockingEventMonitorAttrHelper;
using ClockingEventMonitorPath =
    TalosSimulationDialect::ClockingEventMonitorPathAttrHelper;
using CombinedBooleanBranchingMonitor =
    TalosSimulationDialect::CombinedBooleanBranchingMonitorAttrHelper;
using CombinedBooleanBranchingPairs =
    TalosSimulationDialect::CombinedBooleanBranchingPairsAttrHelper;
using CombinedBooleanBranchingPairsBeforeMinimization = TalosSimulationDialect::
    CombinedBooleanBranchingPairsBeforeMinimizationAttrHelper;
using CombinedBoundedBranchingMonitor =
    TalosSimulationDialect::CombinedBoundedBranchingMonitorAttrHelper;
using CombinedBoundedBranchingPairs =
    TalosSimulationDialect::CombinedBoundedBranchingPairsAttrHelper;
using CombinedBoundedBranchingPairsBeforeMinimization = TalosSimulationDialect::
    CombinedBoundedBranchingPairsBeforeMinimizationAttrHelper;
using ConcurrentAbortCounted =
    TalosSimulationDialect::ConcurrentAbortCountedAttrHelper;
using ConcurrentActionClass =
    TalosSimulationDialect::ConcurrentActionClassAttrHelper;
using ConcurrentActionControl =
    TalosSimulationDialect::ConcurrentActionControlAttrHelper;
using ConcurrentAttemptActionState =
    TalosSimulationDialect::ConcurrentAttemptActionStateAttrHelper;
using ConcurrentAttemptActionStateLoad =
    TalosSimulationDialect::ConcurrentAttemptActionStateLoadAttrHelper;
using ConcurrentAttemptActionStateNext =
    TalosSimulationDialect::ConcurrentAttemptActionStateNextAttrHelper;
using ConcurrentAttemptActionStateStorage =
    TalosSimulationDialect::ConcurrentAttemptActionStateStorageAttrHelper;
using ConcurrentAttemptActionStateStore =
    TalosSimulationDialect::ConcurrentAttemptActionStateStoreAttrHelper;
using ConcurrentAttemptEnable =
    TalosSimulationDialect::ConcurrentAttemptEnableAttrHelper;
using ConcurrentAttemptStart =
    TalosSimulationDialect::ConcurrentAttemptStartAttrHelper;
using ConcurrentEosForcedCompletion =
    TalosSimulationDialect::ConcurrentEosForcedCompletionAttrHelper;
using ConcurrentEosReport =
    TalosSimulationDialect::ConcurrentEosReportAttrHelper;
using ConcurrentEosVacuous =
    TalosSimulationDialect::ConcurrentEosVacuousAttrHelper;
using ConcurrentKillEpoch =
    TalosSimulationDialect::ConcurrentKillEpochAttrHelper;
using ConcurrentKillEpochCheck =
    TalosSimulationDialect::ConcurrentKillEpochCheckAttrHelper;
using ConcurrentKillEpochStorage =
    TalosSimulationDialect::ConcurrentKillEpochStorageAttrHelper;
using ConcurrentMatchCall =
    TalosSimulationDialect::ConcurrentMatchCallAttrHelper;
using ConcurrentMatchCallChain =
    TalosSimulationDialect::ConcurrentMatchCallChainAttrHelper;
using ConcurrentMatchCallKillEpoch =
    TalosSimulationDialect::ConcurrentMatchCallKillEpochAttrHelper;
using ConcurrentReportKillEpoch =
    TalosSimulationDialect::ConcurrentReportKillEpochAttrHelper;
using ConsequentEndOfSimulationStrength =
    TalosSimulationDialect::ConsequentEndOfSimulationStrengthAttrHelper;
using ConsequentFirstMatchEquivalence =
    TalosSimulationDialect::ConsequentFirstMatchEquivalenceAttrHelper;
using CoverSequencePerMatch =
    TalosSimulationDialect::CoverSequencePerMatchAttrHelper;
using AssertionCoverageReport =
    TalosSimulationDialect::AssertionCoverageReportAttrHelper;
using DefaultAssertionFailure =
    TalosSimulationDialect::DefaultAssertionFailureAttrHelper;
using AssertionEpochStorage =
    TalosSimulationDialect::AssertionEpochStorageAttrHelper;
using ReleasedParts = TalosSimulationDialect::ReleasedPartsAttrHelper;
using ReleaseOwnerStorage =
    TalosSimulationDialect::ReleaseOwnerStorageAttrHelper;
using ReleaseEpochStorage =
    TalosSimulationDialect::ReleaseEpochStorageAttrHelper;
using DeferredEpochStorage =
    TalosSimulationDialect::DeferredEpochStorageAttrHelper;
using ImmediateViolationReport =
    TalosSimulationDialect::ImmediateViolationReportAttrHelper;
using ObserverReadsOnly = TalosSimulationDialect::ObserverReadsOnlyAttrHelper;
using ValueSetsStrength = TalosSimulationDialect::ValueSetsStrengthAttrHelper;
using FlushesDeferredReports =
    TalosSimulationDialect::FlushesDeferredReportsAttrHelper;
using DeferredEvaluator = TalosSimulationDialect::DeferredEvaluatorAttrHelper;
using DeferredResult = TalosSimulationDialect::DeferredResultAttrHelper;
using EmptyAntecedentNonoverlap =
    TalosSimulationDialect::EmptyAntecedentNonoverlapAttrHelper;
using EndOfSimulationStrength =
    TalosSimulationDialect::EndOfSimulationStrengthAttrHelper;
using ExpectBoundedAlternatives =
    TalosSimulationDialect::ExpectBoundedAlternativesAttrHelper;
using ExpectBoundedBranching =
    TalosSimulationDialect::ExpectBoundedBranchingAttrHelper;
using ExpectBoundedHorizon =
    TalosSimulationDialect::ExpectBoundedHorizonAttrHelper;
using ExpectBoundedStateWords =
    TalosSimulationDialect::ExpectBoundedStateWordsAttrHelper;
using ExpectDonePath = TalosSimulationDialect::ExpectDonePathAttrHelper;
using ExpectEosCoordinator =
    TalosSimulationDialect::ExpectEosCoordinatorAttrHelper;
using ExpectMonitor = TalosSimulationDialect::ExpectMonitorAttrHelper;
using ExpectMonitorActor = TalosSimulationDialect::ExpectMonitorActorAttrHelper;
using ExpectOneCycleAlternatives =
    TalosSimulationDialect::ExpectOneCycleAlternativesAttrHelper;
using ExpectOneCycleBranching =
    TalosSimulationDialect::ExpectOneCycleBranchingAttrHelper;
using ExpectOperandStrength =
    TalosSimulationDialect::ExpectOperandStrengthAttrHelper;
using ExpectResultPath = TalosSimulationDialect::ExpectResultPathAttrHelper;
using FirstMatchMonitor = TalosSimulationDialect::FirstMatchMonitorAttrHelper;
using FirstMatchPriority = TalosSimulationDialect::FirstMatchPriorityAttrHelper;
using FirstMatchPriorityGroups =
    TalosSimulationDialect::FirstMatchPriorityGroupsAttrHelper;
using FollowedByMonitor = TalosSimulationDialect::FollowedByMonitorAttrHelper;
using GlobalFutureMonitor =
    TalosSimulationDialect::GlobalFutureMonitorAttrHelper;
using GlobalFutureResolver =
    TalosSimulationDialect::GlobalFutureResolverAttrHelper;
using GlobalFutureWait = TalosSimulationDialect::GlobalFutureWaitAttrHelper;
using ImplicationAntecedent =
    TalosSimulationDialect::ImplicationAntecedentAttrHelper;
using ImplicationAntecedentFailure =
    TalosSimulationDialect::ImplicationAntecedentFailureAttrHelper;
using MatchedTracker = TalosSimulationDialect::MatchedTrackerAttrHelper;
using MixedEmptyAntecedentCurrentTickChannels =
    TalosSimulationDialect::MixedEmptyAntecedentCurrentTickChannelsAttrHelper;
using MixedEmptyAntecedentHandoffChannels =
    TalosSimulationDialect::MixedEmptyAntecedentHandoffChannelsAttrHelper;
using MixedEmptyAntecedentNonoverlap =
    TalosSimulationDialect::MixedEmptyAntecedentNonoverlapAttrHelper;
using MonitorCallback = TalosSimulationDialect::MonitorCallbackAttrHelper;
using MulticlockSequenceCoordinator =
    TalosSimulationDialect::MulticlockSequenceCoordinatorAttrHelper;
using MulticlockSequenceEosCoordinator =
    TalosSimulationDialect::MulticlockSequenceEosCoordinatorAttrHelper;
using NegatedOperandEndOfSimulationStrength =
    TalosSimulationDialect::NegatedOperandEndOfSimulationStrengthAttrHelper;
using OverlappedEmptyMatchesIgnored =
    TalosSimulationDialect::OverlappedEmptyMatchesIgnoredAttrHelper;
using PersistentAntecedentFinalHandoff =
    TalosSimulationDialect::PersistentAntecedentFinalHandoffAttrHelper;
using PersistentAntecedentHandoff =
    TalosSimulationDialect::PersistentAntecedentHandoffAttrHelper;
using PersistentAntecedentHandoffStates =
    TalosSimulationDialect::PersistentAntecedentHandoffStatesAttrHelper;
using PersistentDelayAggregateTokens =
    TalosSimulationDialect::PersistentDelayAggregateTokensAttrHelper;
using PersistentDelayAllMatches =
    TalosSimulationDialect::PersistentDelayAllMatchesAttrHelper;
using PersistentDelayImplication =
    TalosSimulationDialect::PersistentDelayImplicationAttrHelper;
using PersistentDelayMinimum =
    TalosSimulationDialect::PersistentDelayMinimumAttrHelper;
using PersistentDelayMonitor =
    TalosSimulationDialect::PersistentDelayMonitorAttrHelper;
using PersistentDelayNonoverlapped =
    TalosSimulationDialect::PersistentDelayNonoverlappedAttrHelper;
using PersistentDelayPrefixHorizon =
    TalosSimulationDialect::PersistentDelayPrefixHorizonAttrHelper;
using PersistentFirstMatchEquivalence =
    TalosSimulationDialect::PersistentFirstMatchEquivalenceAttrHelper;
using PersistentImplicationActivation =
    TalosSimulationDialect::PersistentImplicationActivationAttrHelper;
using PersistentImplicationAntecedentResult =
    TalosSimulationDialect::PersistentImplicationAntecedentResultAttrHelper;
using PersistentImplicationHandoff =
    TalosSimulationDialect::PersistentImplicationHandoffAttrHelper;
using PersistentMonitor = TalosSimulationDialect::PersistentMonitorAttrHelper;
using PostponedDisplay = TalosSimulationDialect::PostponedDisplayAttrHelper;
using WaveformSource = TalosSimulationDialect::WaveformSourceAttrHelper;
using PostponedWaveformAlias =
    TalosSimulationDialect::PostponedWaveformAliasAttrHelper;
using PersistentRepetitionAllMatches =
    TalosSimulationDialect::PersistentRepetitionAllMatchesAttrHelper;
using PersistentRepetitionAntecedent =
    TalosSimulationDialect::PersistentRepetitionAntecedentAttrHelper;
using PersistentRepetitionDfa =
    TalosSimulationDialect::PersistentRepetitionDfaAttrHelper;
using PersistentRepetitionImplication =
    TalosSimulationDialect::PersistentRepetitionImplicationAttrHelper;
using PersistentRepetitionKind =
    TalosSimulationDialect::PersistentRepetitionKindAttrHelper;
using PersistentRepetitionMax =
    TalosSimulationDialect::PersistentRepetitionMaxAttrHelper;
using PersistentRepetitionMin =
    TalosSimulationDialect::PersistentRepetitionMinAttrHelper;
using PersistentRepetitionMonitor =
    TalosSimulationDialect::PersistentRepetitionMonitorAttrHelper;
using PersistentRepetitionNonoverlapped =
    TalosSimulationDialect::PersistentRepetitionNonoverlappedAttrHelper;
using PersistentRepetitionStates =
    TalosSimulationDialect::PersistentRepetitionStatesAttrHelper;
using PersistentRepetitionUnbounded =
    TalosSimulationDialect::PersistentRepetitionUnboundedAttrHelper;
using PersistentUnaryAggregateTokens =
    TalosSimulationDialect::PersistentUnaryAggregateTokensAttrHelper;
using PersistentUnaryImplication =
    TalosSimulationDialect::PersistentUnaryImplicationAttrHelper;
using PersistentUnaryKind =
    TalosSimulationDialect::PersistentUnaryKindAttrHelper;
using PersistentUnaryMinimum =
    TalosSimulationDialect::PersistentUnaryMinimumAttrHelper;
using PersistentUnaryMonitor =
    TalosSimulationDialect::PersistentUnaryMonitorAttrHelper;
using PersistentUnaryNonoverlapped =
    TalosSimulationDialect::PersistentUnaryNonoverlappedAttrHelper;
using PersistentUntilAggregateTokens =
    TalosSimulationDialect::PersistentUntilAggregateTokensAttrHelper;
using PersistentUntilImplication =
    TalosSimulationDialect::PersistentUntilImplicationAttrHelper;
using PersistentUntilInclusive =
    TalosSimulationDialect::PersistentUntilInclusiveAttrHelper;
using PersistentUntilKind =
    TalosSimulationDialect::PersistentUntilKindAttrHelper;
using PersistentUntilMonitor =
    TalosSimulationDialect::PersistentUntilMonitorAttrHelper;
using PersistentUntilNonoverlapped =
    TalosSimulationDialect::PersistentUntilNonoverlappedAttrHelper;
using PersistentUntilStrong =
    TalosSimulationDialect::PersistentUntilStrongAttrHelper;
using ProceduralAssertionAttempt =
    TalosSimulationDialect::ProceduralAssertionAttemptAttrHelper;
using ProceduralAssertionEpochReference =
    TalosSimulationDialect::ProceduralAssertionEpochReferenceAttrHelper;
using ProceduralAssertionEpochValue =
    TalosSimulationDialect::ProceduralAssertionEpochValueAttrHelper;
using PropertyAbortAction =
    TalosSimulationDialect::PropertyAbortActionAttrHelper;
using SampleDefaultCurrent =
    TalosSimulationDialect::SampleDefaultCurrentAttrHelper;
using SampleDefaultDeclared =
    TalosSimulationDialect::SampleDefaultDeclaredAttrHelper;
using SequenceEndpointDefaultClock =
    TalosSimulationDialect::SequenceEndpointDefaultClockAttrHelper;
using SequenceEndpointEvent =
    TalosSimulationDialect::SequenceEndpointEventAttrHelper;
using SequenceEndpointMonitor =
    TalosSimulationDialect::SequenceEndpointMonitorAttrHelper;
using SequenceEndpointPath =
    TalosSimulationDialect::SequenceEndpointPathAttrHelper;
using StrongWeakMonitor = TalosSimulationDialect::StrongWeakMonitorAttrHelper;
using SvaTransitionNormalForm =
    TalosSimulationDialect::SvaTransitionNormalFormAttrHelper;
using SynchronousPropertyAbort =
    TalosSimulationDialect::SynchronousPropertyAbortAttrHelper;
using TemporalPropertyNegation =
    TalosSimulationDialect::TemporalPropertyNegationAttrHelper;
using TemporalPropertyNegationOutsideAbort =
    TalosSimulationDialect::TemporalPropertyNegationOutsideAbortAttrHelper;
using VacuousSequenceAlternatives =
    TalosSimulationDialect::VacuousSequenceAlternativesAttrHelper;
using SteadyUnknown = TalosSimulationDialect::SteadyUnknownAttrHelper;
using ContributionMirrorsNet =
    TalosSimulationDialect::ContributionMirrorsNetAttrHelper;
using ContinuousStore = TalosSimulationDialect::ContinuousStoreAttrHelper;
using PowerMonitor = TalosSimulationDialect::PowerMonitorAttrHelper;
using ComputedPortInput = TalosSimulationDialect::ComputedPortInputAttrHelper;
using DelayQuantum = TalosSimulationDialect::DelayQuantumAttrHelper;
using DelayScale = TalosSimulationDialect::DelayScaleAttrHelper;
using DelayedNet = TalosSimulationDialect::DelayedNetAttrHelper;
using InitiallyUndriven = TalosSimulationDialect::InitiallyUndrivenAttrHelper;
using InitialValue = TalosSimulationDialect::InitialValueAttrHelper;
using InitialDriverX = TalosSimulationDialect::InitialDriverXAttrHelper;
using InterconnectLeafPath =
    TalosSimulationDialect::InterconnectLeafPathAttrHelper;
using InterconnectLeaves = TalosSimulationDialect::InterconnectLeavesAttrHelper;
using InterconnectNettype =
    TalosSimulationDialect::InterconnectNettypeAttrHelper;
using InterconnectVpiType =
    TalosSimulationDialect::InterconnectVpiTypeAttrHelper;
using MosTopologyIds = TalosSimulationDialect::MosTopologyIdsAttrHelper;
using DelayedSignalSource =
    TalosSimulationDialect::DelayedSignalSourceAttrHelper;
using NegativeTimingAdjusted =
    TalosSimulationDialect::NegativeTimingAdjustedAttrHelper;
using NegativeTimingDelayCommit =
    TalosSimulationDialect::NegativeTimingDelayCommitAttrHelper;
using NegativeTimingDelayMonitor =
    TalosSimulationDialect::NegativeTimingDelayMonitorAttrHelper;
using VpiInventoryPruned = TalosSimulationDialect::VpiInventoryPrunedAttrHelper;
using NegativeTimingTransportActivation =
    TalosSimulationDialect::NegativeTimingTransportActivationAttrHelper;
using PassSwitchIds = TalosSimulationDialect::PassSwitchIdsAttrHelper;
using PropagationDelays = TalosSimulationDialect::PropagationDelaysAttrHelper;
using RuntimePropagationUnitDelay =
    TalosSimulationDialect::RuntimePropagationUnitDelayAttrHelper;
using RuntimeChargeDecay = TalosSimulationDialect::RuntimeChargeDecayAttrHelper;
using ResolutionFunctionPath =
    TalosSimulationDialect::ResolutionFunctionPathAttrHelper;
using ResolutionFunctionSymbol =
    TalosSimulationDialect::ResolutionFunctionSymbolAttrHelper;
using SkewDeadlineHelper = TalosSimulationDialect::SkewDeadlineHelperAttrHelper;
using StrengthBank = TalosSimulationDialect::StrengthBankAttrHelper;
using StrengthDriverBank = TalosSimulationDialect::StrengthDriverBankAttrHelper;
using StrengthGroup = TalosSimulationDialect::StrengthGroupAttrHelper;
using TimingAdjustedTicks =
    TalosSimulationDialect::TimingAdjustedTicksAttrHelper;
using TimingCheckArgTicks =
    TalosSimulationDialect::TimingCheckArgTicksAttrHelper;
using TimingCheckCoordinator =
    TalosSimulationDialect::TimingCheckCoordinatorAttrHelper;
using TimingDelayedSourceDelays =
    TalosSimulationDialect::TimingDelayedSourceDelaysAttrHelper;
using TimingDelayedStorageIds =
    TalosSimulationDialect::TimingDelayedStorageIdsAttrHelper;
using TimingDelayedTerminalIndices =
    TalosSimulationDialect::TimingDelayedTerminalIndicesAttrHelper;
using TimingTimerHelper = TalosSimulationDialect::TimingTimerHelperAttrHelper;
using TimingTimerStorage = TalosSimulationDialect::TimingTimerStorageAttrHelper;
using UdpMetadata = TalosSimulationDialect::UdpMetadataAttrHelper;
using UserDefinedNet = TalosSimulationDialect::UserDefinedNetAttrHelper;
using UserNetDriver = TalosSimulationDialect::UserNetDriverAttrHelper;
using UserNetRawDrive = TalosSimulationDialect::UserNetRawDriveAttrHelper;
using AggregateMemberInitializers =
    TalosSimulationDialect::AggregateMemberInitializersAttrHelper;
using AutomaticReferenceCapture =
    TalosSimulationDialect::AutomaticReferenceCaptureAttrHelper;
using Bindings = TalosSimulationDialect::BindingsAttrHelper;
using Callee = TalosSimulationDialect::CalleeAttrHelper;
using CalleeCaptures = TalosSimulationDialect::CalleeCapturesAttrHelper;
using CalleeFormals = TalosSimulationDialect::CalleeFormalsAttrHelper;
using CalleeNonblockingWrittenCaptures =
    TalosSimulationDialect::CalleeNonblockingWrittenCapturesAttrHelper;
using CalleePartWrittenCaptures =
    TalosSimulationDialect::CalleePartWrittenCapturesAttrHelper;
using CalleeReadCaptures = TalosSimulationDialect::CalleeReadCapturesAttrHelper;
/// What a called function reads only in method calls of objects, which adds
/// nothing to an implicit sensitivity (IEEE 1800-2023 9.2.2.2.1).
using CalleeMethodReads = TalosSimulationDialect::CalleeMethodReadsAttrHelper;
using CalleeReadWindows = TalosSimulationDialect::CalleeReadWindowsAttrHelper;
using CalleeContainerReadCaptures =
    TalosSimulationDialect::CalleeContainerReadCapturesAttrHelper;
using CalleeVirtualInterfaceMethodWrites =
    TalosSimulationDialect::CalleeVirtualInterfaceMethodWritesAttrHelper;
using CalleeVirtualInterfaceNonblockingWrites =
    TalosSimulationDialect::CalleeVirtualInterfaceNonblockingWritesAttrHelper;
using CalleeVirtualInterfacePartWrites =
    TalosSimulationDialect::CalleeVirtualInterfacePartWritesAttrHelper;
using CalleeVirtualInterfaceReads =
    TalosSimulationDialect::CalleeVirtualInterfaceReadsAttrHelper;
using CalleeVirtualInterfaceWholeWrites =
    TalosSimulationDialect::CalleeVirtualInterfaceWholeWritesAttrHelper;
using CalleeWholeWrittenCaptures =
    TalosSimulationDialect::CalleeWholeWrittenCapturesAttrHelper;
using CalleeWrittenCaptures =
    TalosSimulationDialect::CalleeWrittenCapturesAttrHelper;
using CaptureKind = TalosSimulationDialect::CaptureKindAttrHelper;
using ClassBitstreamAllowHiddenRoot =
    TalosSimulationDialect::ClassBitstreamAllowHiddenRootAttrHelper;
using ClassBitstreamBytecodeFunction =
    TalosSimulationDialect::ClassBitstreamBytecodeFunctionAttrHelper;
using ClassBitstreamBytecodeSite =
    TalosSimulationDialect::ClassBitstreamBytecodeSiteAttrHelper;
using ClassBitstreamMember =
    TalosSimulationDialect::ClassBitstreamMemberAttrHelper;
using ClassBitstreamSource =
    TalosSimulationDialect::ClassBitstreamSourceAttrHelper;
using ClassBitstreamVisibility =
    TalosSimulationDialect::ClassBitstreamVisibilityAttrHelper;
using ClassBitstreamWidth =
    TalosSimulationDialect::ClassBitstreamWidthAttrHelper;
using ClassField = TalosSimulationDialect::ClassFieldAttrHelper;
using ClassInstance = TalosSimulationDialect::ClassInstanceAttrHelper;
using ClassMethod = TalosSimulationDialect::ClassMethodAttrHelper;
using ClassSignature = TalosSimulationDialect::ClassSignatureAttrHelper;
using ClassSlot = TalosSimulationDialect::ClassSlotAttrHelper;
using ClassSuper = TalosSimulationDialect::ClassSuperAttrHelper;
using ClassVirtual = TalosSimulationDialect::ClassVirtualAttrHelper;
using ConstantValue = TalosSimulationDialect::ConstantValueAttrHelper;
using Constructor = TalosSimulationDialect::ConstructorAttrHelper;
using ControlTargetId = TalosSimulationDialect::ControlTargetIdAttrHelper;
using CovergroupBlockEventSampleEvaluator =
    TalosSimulationDialect::CovergroupBlockEventSampleEvaluatorAttrHelper;
using CovergroupEventSampleEvaluator =
    TalosSimulationDialect::CovergroupEventSampleEvaluatorAttrHelper;
using CovergroupStrobeSampleEvaluator =
    TalosSimulationDialect::CovergroupStrobeSampleEvaluatorAttrHelper;
using EventExplicitInitializer =
    TalosSimulationDialect::EventExplicitInitializerAttrHelper;
using ForeachIteratorObserverCapture =
    TalosSimulationDialect::ForeachIteratorObserverCaptureAttrHelper;
using ForkCodeUnitId = TalosSimulationDialect::ForkCodeUnitIdAttrHelper;
using InitializeField = TalosSimulationDialect::InitializeFieldAttrHelper;
using InitializeNet = TalosSimulationDialect::InitializeNetAttrHelper;
using InitializeStatic = TalosSimulationDialect::InitializeStaticAttrHelper;
using InitializeSubelement =
    TalosSimulationDialect::InitializeSubelementAttrHelper;
using InitializeTypeOptionKind =
    TalosSimulationDialect::InitializeTypeOptionKindAttrHelper;
using InitializeTypeOptionOwner =
    TalosSimulationDialect::InitializeTypeOptionOwnerAttrHelper;
using IsTask = TalosSimulationDialect::IsTaskAttrHelper;
using Lowered = TalosSimulationDialect::LoweredAttrHelper;
using MakesReferencedElement =
    TalosSimulationDialect::MakesReferencedElementAttrHelper;
using PostponedChecked = TalosSimulationDialect::PostponedCheckedAttrHelper;
using NbaEventCodeUnitId = TalosSimulationDialect::NbaEventCodeUnitIdAttrHelper;
using NbaEventAction = TalosSimulationDialect::NbaEventActionAttrHelper;
using ClockingEdgeSampler =
    TalosSimulationDialect::ClockingEdgeSamplerAttrHelper;
using ImplicitEventWait = TalosSimulationDialect::ImplicitEventWaitAttrHelper;
using ImplicitWrites = TalosSimulationDialect::ImplicitWritesAttrHelper;
using NoImplicitSensitivity =
    TalosSimulationDialect::NoImplicitSensitivityAttrHelper;
using ClockingIndex = TalosSimulationDialect::ClockingIndexAttrHelper;
using NbaEventHierarchy = TalosSimulationDialect::NbaEventHierarchyAttrHelper;
using Observer = TalosSimulationDialect::ObserverAttrHelper;
using ObserverCaptures = TalosSimulationDialect::ObserverCapturesAttrHelper;
using ObserverCoercedType =
    TalosSimulationDialect::ObserverCoercedTypeAttrHelper;
using ObserverDependencies =
    TalosSimulationDialect::ObserverDependenciesAttrHelper;
using ObserverResult = TalosSimulationDialect::ObserverResultAttrHelper;
using Placeholder = TalosSimulationDialect::PlaceholderAttrHelper;
using PreparedInitializer =
    TalosSimulationDialect::PreparedInitializerAttrHelper;
using ResumableControlTarget =
    TalosSimulationDialect::ResumableControlTargetAttrHelper;
using ExternalControlTarget =
    TalosSimulationDialect::ExternalControlTargetAttrHelper;
using OutermostScopeDisable =
    TalosSimulationDialect::OutermostScopeDisableAttrHelper;
using ReturnVariablePath = TalosSimulationDialect::ReturnVariablePathAttrHelper;
using ReportsManagedReads =
    TalosSimulationDialect::ReportsManagedReadsAttrHelper;
using ReportsCalleeReads = TalosSimulationDialect::ReportsCalleeReadsAttrHelper;
using RepeatableCall = TalosSimulationDialect::RepeatableCallAttrHelper;
using HistoryCall = TalosSimulationDialect::HistoryCallAttrHelper;
using ReadsSampledValues = TalosSimulationDialect::ReadsSampledValuesAttrHelper;
using ReadsSampledDefaults =
    TalosSimulationDialect::ReadsSampledDefaultsAttrHelper;
using NeverWritten = TalosSimulationDialect::NeverWrittenAttrHelper;
using SampledExternalReads =
    TalosSimulationDialect::SampledExternalReadsAttrHelper;
using SampledCallTarget = TalosSimulationDialect::SampledCallTargetAttrHelper;
using SampledCallReads = TalosSimulationDialect::SampledCallReadsAttrHelper;
using AlwaysTrueGate = TalosSimulationDialect::AlwaysTrueGateAttrHelper;
using UnwrittenTrueGate = TalosSimulationDialect::UnwrittenTrueGateAttrHelper;
using SampledObserver = TalosSimulationDialect::SampledObserverAttrHelper;
using StaticClassProperty =
    TalosSimulationDialect::StaticClassPropertyAttrHelper;
using EmptyRandomizeHook = TalosSimulationDialect::EmptyRandomizeHookAttrHelper;
using StaticClassReceiver =
    TalosSimulationDialect::StaticClassReceiverAttrHelper;
using StaticInitializer = TalosSimulationDialect::StaticInitializerAttrHelper;
using StaticNetConstant = TalosSimulationDialect::StaticNetConstantAttrHelper;
using StaticSiteId = TalosSimulationDialect::StaticSiteIdAttrHelper;
using SubroutineStorage = TalosSimulationDialect::SubroutineStorageAttrHelper;
using AwaitedStorage = TalosSimulationDialect::AwaitedStorageAttrHelper;
using UnstoredVariable = TalosSimulationDialect::UnstoredVariableAttrHelper;
using StaticArguments = TalosSimulationDialect::StaticArgumentsAttrHelper;
using ThisArgument = TalosSimulationDialect::ThisArgumentAttrHelper;
using TypeOptionItemQualifier =
    TalosSimulationDialect::TypeOptionItemQualifierAttrHelper;
using VirtualInterfaceCallees =
    TalosSimulationDialect::VirtualInterfaceCalleesAttrHelper;
using VirtualInterfaceClockEvents =
    TalosSimulationDialect::VirtualInterfaceClockEventsAttrHelper;
using VirtualInterfaceClockingOutput =
    TalosSimulationDialect::VirtualInterfaceClockingOutputAttrHelper;
using VirtualInterfacePorts =
    TalosSimulationDialect::VirtualInterfacePortsAttrHelper;
using VirtualInterfaceMember =
    TalosSimulationDialect::VirtualInterfaceMemberAttrHelper;
/// The clocking block, by hierarchical name, of the clocking input whose sample
/// a storage holds.
using ClockingSampleBlock =
    TalosSimulationDialect::ClockingSampleBlockAttrHelper;
using VirtualInterfaceParentMember =
    TalosSimulationDialect::VirtualInterfaceParentMemberAttrHelper;
using VirtualInterfaceReceiverMembers =
    TalosSimulationDialect::VirtualInterfaceReceiverMembersAttrHelper;
using VoidFunction = TalosSimulationDialect::VoidFunctionAttrHelper;
using UnknownBitReferences =
    TalosSimulationDialect::UnknownBitReferencesAttrHelper;
using PassesWritableReference =
    TalosSimulationDialect::PassesWritableReferenceAttrHelper;
using ActivationDefaultSlot =
    TalosSimulationDialect::ActivationDefaultSlotAttrHelper;
using BytecodeReadOnly = TalosSimulationDialect::BytecodeReadOnlyAttrHelper;
using DescriptorAggregateType =
    TalosSimulationDialect::DescriptorAggregateTypeAttrHelper;
using DescriptorId = TalosSimulationDialect::DescriptorIdAttrHelper;
using DescriptorIndices = TalosSimulationDialect::DescriptorIndicesAttrHelper;
using DescriptorLow = TalosSimulationDialect::DescriptorLowAttrHelper;
using DescriptorPackedLow =
    TalosSimulationDialect::DescriptorPackedLowAttrHelper;
using DescriptorRootType = TalosSimulationDialect::DescriptorRootTypeAttrHelper;
using FlushedPrivateSlot = TalosSimulationDialect::FlushedPrivateSlotAttrHelper;
using GcPollFree = TalosSimulationDialect::GcPollFreeAttrHelper;
using HierarchicalName = TalosSimulationDialect::HierarchicalNameAttrHelper;
using FailedStatement = TalosSimulationDialect::FailedStatementAttrHelper;
using DisplayPaths = TalosSimulationDialect::DisplayPathsAttrHelper;
using Rematerialized = TalosSimulationDialect::RematerializedAttrHelper;
using VpiAnchor = TalosSimulationDialect::VpiAnchorAttrHelper;
using VpiDefinitionMember =
    TalosSimulationDialect::VpiDefinitionMemberAttrHelper;
using VpiExpressionIdentifier =
    TalosSimulationDialect::VpiExpressionIdentifierAttrHelper;
using VpiStatementId = TalosSimulationDialect::VpiStatementIdAttrHelper;
using VpiStatementOwner = TalosSimulationDialect::VpiStatementOwnerAttrHelper;
using VpiStatementScope = TalosSimulationDialect::VpiStatementScopeAttrHelper;
using VpiCallSite = TalosSimulationDialect::VpiCallSiteAttrHelper;
using VpiResolutionNet = TalosSimulationDialect::VpiResolutionNetAttrHelper;
using VpiDelayCells = TalosSimulationDialect::VpiDelayCellsAttrHelper;
using VpiDelaySite = TalosSimulationDialect::VpiDelaySiteAttrHelper;
using VpiDelaySiteDrivers =
    TalosSimulationDialect::VpiDelaySiteDriversAttrHelper;
using VpiPrimitiveDelays =
    TalosSimulationDialect::VpiPrimitiveDelaysAttrHelper;
using VpiPrimitiveDelayCodeUnit =
    TalosSimulationDialect::VpiPrimitiveDelayCodeUnitAttrHelper;
using VpiPrimitiveDelaySource =
    TalosSimulationDialect::VpiPrimitiveDelaySourceAttrHelper;
using VpiPrimitiveDelayCorners =
    TalosSimulationDialect::VpiPrimitiveDelayCornersAttrHelper;
using VpiPrimitiveDelayWritePolicy =
    TalosSimulationDialect::VpiPrimitiveDelayWritePolicyAttrHelper;
using BasicTimingCheck = TalosSimulationDialect::BasicTimingCheckAttrHelper;
using StoredParameter = TalosSimulationDialect::StoredParameterAttrHelper;
using VpiTimingCheckLimits =
    TalosSimulationDialect::VpiTimingCheckLimitsAttrHelper;
using VpiTimingCheckLimitCorners =
    TalosSimulationDialect::VpiTimingCheckLimitCornersAttrHelper;
using VpiTimingCheckHasNotifier =
    TalosSimulationDialect::VpiTimingCheckHasNotifierAttrHelper;
using VpiTimingCheckWritePolicy =
    TalosSimulationDialect::VpiTimingCheckWritePolicyAttrHelper;
using VpiUdpDefinition = TalosSimulationDialect::VpiUdpDefinitionAttrHelper;
using VpiUdpRows = TalosSimulationDialect::VpiUdpRowsAttrHelper;
using VpiUdpInitial = TalosSimulationDialect::VpiUdpInitialAttrHelper;
using VpiUdpRow = TalosSimulationDialect::VpiUdpRowAttrHelper;
using VpiLocal = TalosSimulationDialect::VpiLocalAttrHelper;
using VpiDeclaredType = TalosSimulationDialect::VpiDeclaredTypeAttrHelper;
using VpiIODirection = TalosSimulationDialect::VpiIoDirectionAttrHelper;
using VpiEnumTypespec = TalosSimulationDialect::VpiEnumTypespecAttrHelper;
using VpiStringConstant = TalosSimulationDialect::VpiStringConstantAttrHelper;
using VpiExpressionMemberIndex =
    TalosSimulationDialect::VpiExpressionMemberIndexAttrHelper;
using VpiFrameInstrumentation =
    TalosSimulationDialect::VpiFrameInstrumentationAttrHelper;
using VpiAutomatic = TalosSimulationDialect::VpiAutomaticAttrHelper;
using VpiCellInstance = TalosSimulationDialect::VpiCellInstanceAttrHelper;
using VpiImplicitGenerate =
    TalosSimulationDialect::VpiImplicitGenerateAttrHelper;
using VpiAssertionLabel = TalosSimulationDialect::VpiAssertionLabelAttrHelper;
using VpiAssertionClock = TalosSimulationDialect::VpiAssertionClockAttrHelper;
using VpiAssertionClockInferred =
    TalosSimulationDialect::VpiAssertionClockInferredAttrHelper;
using VpiAssertionClockOrigin =
    TalosSimulationDialect::VpiAssertionClockOriginAttrHelper;
using VpiDefDelayMode = TalosSimulationDialect::VpiDefDelayModeAttrHelper;
using DefaultDecayTime = TalosSimulationDialect::DefaultDecayTimeAttrHelper;
using DefaultTriregStrength =
    TalosSimulationDialect::DefaultTriregStrengthAttrHelper;
using VpiDefinitionName = TalosSimulationDialect::VpiDefinitionNameAttrHelper;
using VpiDefNetType = TalosSimulationDialect::VpiDefNetTypeAttrHelper;
using VpiUnconnDrive = TalosSimulationDialect::VpiUnconnDriveAttrHelper;
using VpiDefaultClocking = TalosSimulationDialect::VpiDefaultClockingAttrHelper;
using VpiIdentityDelegated =
    TalosSimulationDialect::VpiIdentityDelegatedAttrHelper;
using InternalState = TalosSimulationDialect::InternalStateAttrHelper;
using VpiBoxType = TalosSimulationDialect::VpiBoxTypeAttrHelper;
using VpiSourceTypeIdentity =
    TalosSimulationDialect::VpiSourceTypeIdentityAttrHelper;
using VpiTop = TalosSimulationDialect::VpiTopAttrHelper;
using DumpportsScope = TalosSimulationDialect::DumpportsScopeAttrHelper;
using DynamicCastEnumValues =
    TalosSimulationDialect::DynamicCastEnumValuesAttrHelper;
using DynamicCastTask = TalosSimulationDialect::DynamicCastTaskAttrHelper;
using EnumFormatNames = TalosSimulationDialect::EnumFormatNamesAttrHelper;
using EnumFormatValues = TalosSimulationDialect::EnumFormatValuesAttrHelper;
using EnumFormats = TalosSimulationDialect::EnumFormatsAttrHelper;
using EnumMethodNames = TalosSimulationDialect::EnumMethodNamesAttrHelper;
using EnumMethodValues = TalosSimulationDialect::EnumMethodValuesAttrHelper;
using BooleanMinimizations =
    TalosSimulationDialect::BooleanMinimizationsAttrHelper;

} // namespace talos::sim::metadata

namespace talos::sim {

/// A part of a released variable that one assignment drives (IEEE 1800-2023
/// 10.6.2). The release advances the counter `epoch`. If `owner` is not -1, the
/// assignment is a procedural assign, and this happens only while the storage
/// `owner` holds `epoch`. With `immediate`, the part keeps the forced value
/// until the assignment is evaluated. A width of 0 stands for the whole target.
struct ReleasedPart {
  int64_t offset, width, epoch, owner, immediate;

  static llvm::SmallVector<ReleasedPart, 1>
  decode(mlir::DenseI64ArrayAttr attr) {
    llvm::SmallVector<ReleasedPart, 1> parts;
    if (attr)
      for (auto v = attr.asArrayRef(); !v.empty(); v = v.drop_front(5))
        parts.push_back({v[0], v[1], v[2], v[3], v[4]});
    return parts;
  }
};

using discardable::get;
using discardable::has;
using discardable::mark;
using discardable::named;
using discardable::remove;
using discardable::set;

/// Resolves compiler paths using the design's sorted display-path dictionary.
class DisplayPathResolver {
public:
  explicit DisplayPathResolver(mlir::Operation *design);

  /// Substitute the longest recorded prefix ending at a component boundary.
  /// The result may reference `path`, the dictionary, or `storage`, which is
  /// used to join a display prefix with its suffix. `path` must not reference
  /// `storage`.
  llvm::StringRef resolve(llvm::StringRef path,
                          llvm::SmallVectorImpl<char> &storage) const;

private:
  llvm::ArrayRef<mlir::NamedAttribute> paths;
};

/// Resolve a compiler path for a caller with a single lookup.
llvm::StringRef getDisplayPath(mlir::Operation *design, llvm::StringRef path,
                               llvm::SmallVectorImpl<char> &storage);

/// Records in `design` the authored spelling of each compiler path in `paths`,
/// which no recorded path names yet.
void addDisplayPaths(mlir::Operation *design,
                     llvm::ArrayRef<mlir::NamedAttribute> paths);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONDIALECT_H
