add_mlir_library(TalosAnalysisTestPasses
  AccessFootprintAnalysisTestPass.cpp
  ActivationMemoryAnalysisTestPass.cpp
  ActivationPhaseAnalysisTestPass.cpp
  ActivationSupportAnalysisTestPass.cpp
  BytecodeImageTestPass.cpp
  BytecodeBootstrapTestPass.cpp
  ClockInferenceAnalysisTestPass.cpp
  DPIEffectAnalysisTestPass.cpp
  ClassDispatchAnalysisTestPass.cpp
  CombinationalDependencyAnalysisTestPass.cpp
  CoverageSchemaTestPass.cpp
  ManagedClassLayoutAnalysisTestPass.cpp
  ManagedCollectionAnalysisTestPass.cpp
  LocalStorageAnalysisTestPass.cpp
  LocalUnknownAnalysisTestPass.cpp
  SteadyUnknownAnalysisTestPass.cpp
  NativeAOTAnalysisTestPass.cpp
  NativeWordAnalysisTestPass.cpp
  MonitorWatchTestPass.cpp
  WaiterLoadTestPass.cpp
  NativeMethodEligibilityAnalysisTestPass.cpp
  NativeSizeCensusTestPass.cpp
  NativeStateLayoutAnalysisTestPass.cpp
  ProcessWriteAnalysisTestPass.cpp
  RandomProgramTestPass.cpp
  RedundantWakeupAnalysisTestPass.cpp
  RegisterAnalysisTestPasses.cpp
  SimulationEffectAnalysisTestPass.cpp
  SimulationProcessFrameAnalysisTestPass.cpp
  SimulationScheduleAnalysisTestPass.cpp
  SimulationVPIAnalysisTestPass.cpp
  StaticSpecializationAnalysisTestPass.cpp
  SourceAssignmentAnalysisTestPass.cpp
  SourceMemoryAnalysisTestPass.cpp
  SourcePurityAnalysisTestPass.cpp
  SourceNameAnalysisTestPass.cpp
  StateDomainTestPass.cpp
  StorageWriteAnalysisTestPass.cpp
  TaskActivationAnalysisTestPass.cpp
  ThreadObservationAnalysisTestPass.cpp
  WaitStabilityAnalysisTestPass.cpp
  ModuleTestPasses.cpp
  NativeBackendTestPipeline.cpp
  ValueInterfacesTestPass.cpp
  VPIGateExposureAnalysisTestPass.cpp

  EXCLUDE_FROM_LIBMLIR
  DISABLE_INSTALL

  DEPENDS
  TalosSimulationOpsIncGen

  LINK_COMPONENTS Core TargetParser
  LINK_LIBS PUBLIC
  TalosCoverage
  TalosIR
  TalosSimulationAnalysis
  TalosToSimulation
  TalosScheduleTransforms
  TalosSimulationIR
  TalosSimulationTransforms
  TalosSimulationToLLVMCoroutine
  MLIRArithDialect
  MLIRAsmParser
  MLIRIR
  MLIRLLVMDialect
  MLIRPass
  MLIRSCFDialect
  MLIRSCFUtils
  MLIRUBDialect
)

target_include_directories(TalosAnalysisTestPasses PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)

include(${PROJECT_SOURCE_DIR}/cmake/TalosPrecompiledHeaders.cmake)
talos_precompile_headers(TalosAnalysisTestPasses
  "${PROJECT_SOURCE_DIR}/include/talos/Dialect/Simulation/SimulationOps.h"
  <mlir/Pass/Pass.h>)
