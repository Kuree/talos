add_mlir_library(TalosSimulationToSchedule
  PARTIAL_SOURCES_INTENDED
  BuildComputeGraph.cpp
  ComputeGraph.cpp
  ExtractPeriodicClocks.cpp
  MaterializeClockedControl.cpp
  SimulationToSchedule.cpp
  SleepUnwrittenSamples.cpp
  Utils.cpp
  DEPENDS
  TalosConversionPassIncGen
  LINK_LIBS PUBLIC
  TalosSimulationAnalysis
  TalosSimulationIR
  TalosSimulationTransforms
  TalosScheduleIR
  MLIRArithDialect
  MLIRControlFlowDialect
  MLIRPass
  MLIRTransforms
)

# Refinement after native storage/actor identities are known. This owns plan
# derivation; LLVM globals, runtime calls and ABI emission stay in the backend.
add_mlir_library(TalosSimulationToScheduleNative
  PARTIAL_SOURCES_INTENDED
  NativeSchedulePasses.cpp
  NativeEvalPlanning.cpp
  NativePlanning.cpp
  NativeNBAPlanning.cpp
  NativeStartAdmission.cpp
  NativeStaticWait.cpp
  DEPENDS
  TalosConversionPassIncGen
  LINK_LIBS PUBLIC
  TalosScheduleTransforms
  TalosSimulationIR
  TalosSimulationAnalysis
  MLIRArithDialect
  MLIRControlFlowDialect
  MLIRLLVMDialect
  MLIRTransforms
)
target_include_directories(TalosSimulationToScheduleNative PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include")
