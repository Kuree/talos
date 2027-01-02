add_mlir_library(TalosSimulationIR
  SimulationAttributes.cpp
  SimulationCanonicalization.cpp
  SimulationContainerOps.cpp
  SimulationDeclOps.cpp
  SimulationDesignVerifier.cpp
  SimulationDesignVerifierAnchors.cpp
  SimulationDesignVerifierCode.cpp
  SimulationDesignVerifierDefinitions.cpp
  SimulationDesignVerifierRelations.cpp
  SimulationDesignVerifierTypes.cpp
  SimulationDialect.cpp
  SimulationProcessOps.cpp
  SimulationProcessReport.cpp
  SimulationTimingOps.cpp
  SimulationTypes.cpp
  SimulationVPI.cpp
  SimulationVPIExpressions.cpp
  SimulationVPIReferences.cpp
  SimulationVPIInterfaceDispatch.cpp
  SimulationValueInterfaces.cpp
  SimulationOpDefs0.cpp
  SimulationOpDefs1.cpp
  SimulationOpDefs2.cpp
  SimulationOpDefs3.cpp

  DEPENDS
  TalosCoverageAttrsIncGen
  TalosCoverageDialectIncGen
  TalosDPIAttrsIncGen
  TalosDPIDialectIncGen
  TalosDPIEnumsIncGen
  TalosDesignReflectionIncGen
  TalosNativeAttrsIncGen
  TalosNativeDialectIncGen
  TalosScheduleAttrsIncGen
  TalosScheduleOpsIncGen
  TalosScheduleDialectIncGen
  TalosSimulationDialectIncGen
  TalosSimulationEnumsIncGen
  TalosSimulationAttrsIncGen
  TalosSimulationOpsIncGen
  TalosSimulationTypesIncGen
  TalosVPIObjectModelIncGen
  TalosLogicTransferInterfaceIncGen
  TalosScheduleAttrInterfacesIncGen
  TalosSuspensionInterfacesIncGen

  LINK_LIBS PUBLIC
  TalosSupport
  TalosInterfaces
  TalosCoverageIR
  TalosDPIIR
  TalosNativeIR
  TalosRuntimeIR
  MLIRCallInterfaces
  MLIRCastInterfaces
  MLIRArithDialect
  MLIRMathDialect
  MLIRControlFlowInterfaces
  MLIRFunctionInterfaces
  MLIRInferTypeOpInterface
  MLIRInferIntRangeCommon
  MLIRInferIntRangeInterface
  MLIRIR
  MLIRLLVMDialect
  MLIRMemorySlotInterfaces
  MLIRSideEffectInterfaces
  MLIRViewLikeInterface
)

target_link_libraries(TalosSimulationIR PUBLIC TalosScheduleIR)

target_include_directories(TalosSimulationIR PRIVATE
  "${PROJECT_SOURCE_DIR}/runtime/include"
)

add_subdirectory(Transforms)
