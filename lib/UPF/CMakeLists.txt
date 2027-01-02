add_mlir_library(TalosUPF
  Execute.cpp
  SaveIntent.cpp
  DesignQuery.cpp
  DesignAttributes.cpp
  PortAttributes.cpp
  PortSupply.cpp
  CrossingSelection.cpp
  PortDesignAttributes.cpp
  DesignAttributeBehavior.cpp
  DomainExtent.cpp
  CompositeDomains.cpp
  BooleanExpression.cpp
  SupplyExpression.cpp
  PowerState.cpp
  PowerStateGroup.cpp
  StateTransitions.cpp
  PowerStateControls.cpp
  Replay.cpp
  ControlReference.cpp
  SupplyNetwork.cpp
  SupplyRelations.cpp
  NormalizeEquivalences.cpp
  Elaborate.cpp
  Retention.cpp
  RetentionSelection.cpp
  BalloonRetention.cpp
  ClockSnapshot.cpp
  OrdinaryWrites.cpp
  PublicationBarriers.cpp
  ReferenceWindow.cpp
  ElaborateSupply.cpp
  DEPENDS TalosASTOpsIncGen TalosSimulationOpsIncGen TalosUPFOpsIncGen
    TalosUPFAttrsIncGen TalosUPFEnumsIncGen TalosUPFPassesIncGen
  LINK_LIBS PUBLIC TalosUPFIR TalosIR TalosSimulationIR
    MLIRArithDialect MLIRControlFlowDialect MLIRIR MLIRPass)
if(TALOS_ENABLE_UPF)
  target_compile_definitions(obj.TalosUPF PRIVATE
    TALOS_ENABLE_UPF=1 TALOS_TCL_LIBRARY_DIR="${TALOS_TCL_LIBRARY_DIR}")
  target_link_libraries(TalosUPF PRIVATE TalosTclCore)
  target_link_libraries(obj.TalosUPF PRIVATE TalosTclCore)
endif()
