add_mlir_dialect_library(TalosSimulationTransforms
  AliasPortConnections.cpp
  AnnotateSteadyUnknown.cpp
  CaptureObserverValues.cpp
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
  MarkContributionMirrors.cpp
  PrivateArgumentCopies.cpp
  PruneAssignedContainers.cpp
  PruneProceduralPathMarks.cpp
  PruneVPIInventory.cpp
  Inline.cpp
  PropagateInitializedStorage.cpp
  RefineContinuousSensitivity.cpp
  FindReadOnlyConditions.cpp
  FindTimeDependentArguments.cpp
  NarrowMonitorReads.cpp
  ReportCalleeReads.cpp
  SCCP.cpp
  SimplifyBodies.cpp
  SpecializeWaits.cpp
  ResolveCallerRegions.cpp
  SymbolDCE.cpp
  ThreadSuspension.cpp
  TwoStateEvaluation.cpp
  UnrollBoundedLoops.cpp

  DEPENDS
  TalosSimulationPassIncGen

  LINK_LIBS PUBLIC
  TalosSimulationToSchedule
  TalosScheduleTransforms
  TalosIR
  TalosSimulationAnalysis
  TalosSimulationIR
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
