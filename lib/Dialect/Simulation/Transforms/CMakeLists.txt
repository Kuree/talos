add_mlir_dialect_library(TalosSimulationTransforms
  AliasPortConnections.cpp
  AnnotateSteadyUnknown.cpp
  CaptureObserverValues.cpp
  ClassBitstreamPlan.cpp
  CoalesceContinuousDrivers.cpp
  CompileRandomPlans.cpp
  CopyRefArguments.cpp
  DevirtualizeClassCalls.cpp
  FoldSelectionTests.cpp
  FoldSmallDomains.cpp
  ForwardCopyProcesses.cpp
  EliminateDeadBoundaries.cpp
  EliminateDeadCaptures.cpp
  ExpandManagedSelects.cpp
  InsertGCPolls.cpp
  ManagedClassLayout.cpp
  MarkContributionMirrors.cpp
  MarkStateOnlyWaits.cpp
  PrivateArgumentCopies.cpp
  ProcessCleanup.cpp
  PromoteLocalViews.cpp
  PruneAssignedContainers.cpp
  PruneOwnUpdateWaits.cpp
  PruneVPIInventory.cpp
  Inline.cpp
  PropagateInitializedStorage.cpp
  RefineContinuousSensitivity.cpp
  FindReadOnlyConditions.cpp
  NarrowMonitorReads.cpp
  ReportCalleeReads.cpp
  ReportMonitorReads.cpp
  SCCP.cpp
  SimplifyBodies.cpp
  SourceMemoryForwarding.cpp
  SpecializeWaits.cpp
  ResolveCallerRegions.cpp
  SymbolDCE.cpp
  ThreadSuspension.cpp
  TwoStateEvaluation.cpp
  UnrollBoundedLoops.cpp
  VerifyPostponedChanges.cpp

  DEPENDS
  TalosSimulationPassIncGen

  LINK_LIBS PUBLIC
  TalosSimulationAnalysis
  TalosSimulationIR
  TalosTransforms
  TalosSolver
  MLIRAnalysis
  MLIRArithDialect
  MLIRControlFlowDialect
  MLIRIR
  MLIRPass
  MLIRTransforms
)

target_include_directories(TalosSimulationTransforms PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)
target_include_directories(obj.TalosSimulationTransforms PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)
