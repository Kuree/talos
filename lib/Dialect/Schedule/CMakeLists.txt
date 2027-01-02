add_mlir_library(TalosScheduleIR
  ScheduleOps.cpp
  Export.cpp
  ScheduleDialect.cpp
  ScheduleAttributes.cpp
  ScheduleFields.cpp
  DEPENDS
  TalosScheduleOpsIncGen
  TalosScheduleFieldsIncGen
  TalosScheduleDialectIncGen
  TalosScheduleAttrsIncGen
  TalosScheduleEnumsIncGen
  # ScheduleOps.cpp includes the Simulation ops it schedules.
  TalosSimulationDialectIncGen
  TalosSimulationEnumsIncGen
  TalosSimulationAttrsIncGen
  TalosSimulationOpsIncGen
  TalosSimulationTypesIncGen
  TalosScheduleAttrInterfacesIncGen
  TalosSuspensionInterfacesIncGen
  LINK_LIBS PUBLIC
  TalosInterfaces
  MLIRArithDialect
  MLIRControlFlowInterfaces
  MLIRFunctionInterfaces
  MLIRLLVMDialect
  MLIRSideEffectInterfaces
  MLIRViewLikeInterface
  MLIRTransformUtils
  MLIRIR
)
# These dialects share typed scheduling sites and native process operands.
# Record their mutual linkage on the static archives, not on the independent
# object-library compilation targets created by add_mlir_library.
target_link_libraries(TalosScheduleIR PUBLIC TalosSimulationIR)
# Ready-set verification sizes a set by the runtime's layout.
target_include_directories(TalosScheduleIR PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)
add_subdirectory(Transforms)
