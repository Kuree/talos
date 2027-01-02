add_mlir_library(TalosInterfaces
  LogicTransferInterface.cpp
  ScheduleAttrInterfaces.cpp
  SemanticASTInterface.cpp
  SuspensionInterfaces.cpp

  DEPENDS
  TalosLogicTransferInterfaceIncGen
  TalosScheduleAttrInterfacesIncGen
  TalosSemanticASTInterfaceIncGen
  TalosSuspensionInterfacesIncGen

  LINK_LIBS PUBLIC
  MLIRIR
)
