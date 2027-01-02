add_mlir_library(TalosScheduleBase
  ScheduleEnums.cpp
  ScheduleFields.cpp

  PARTIAL_SOURCES_INTENDED

  DEPENDS
  TalosScheduleEnumsIncGen
  TalosScheduleFieldsIncGen

  LINK_LIBS PUBLIC
  MLIRIR
)

add_mlir_library(TalosScheduleIR
  ScheduleOps.cpp
  Export.cpp
  ScheduleDialect.cpp
  ScheduleAttributes.cpp

  PARTIAL_SOURCES_INTENDED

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
  TalosScheduleBase
  TalosInterfaces
  TalosSimulationIR
  MLIRArithDialect
  MLIRControlFlowInterfaces
  MLIRFunctionInterfaces
  MLIRLLVMDialect
  MLIRSideEffectInterfaces
  MLIRViewLikeInterface
  MLIRTransformUtils
  MLIRIR
)
# Ready-set verification sizes a set by the runtime's layout.
target_include_directories(TalosScheduleIR PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)
add_subdirectory(Transforms)
