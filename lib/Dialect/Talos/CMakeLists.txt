add_mlir_library(TalosIR
  TalosDialect.cpp
  TalosSemanticTraits.cpp
  TalosSourceVerifiers.cpp
  TalosASTOpDefs0.cpp
  TalosASTOpDefs1.cpp
  TalosASTOpDefs2.cpp
  TalosASTOpDefs3.cpp

  DEPENDS
  TalosCoverageAttrsIncGen
  TalosCoverageDialectIncGen
  TalosDialectIncGen
  TalosASTOpsIncGen
  TalosEnumsIncGen
  TalosOpsIncGen
  TalosTypesIncGen
  TalosSemanticASTInterfaceIncGen

  LINK_LIBS PUBLIC
  TalosInterfaces
  MLIRBytecodeOpInterface
  MLIRIR
  MLIRSideEffectInterfaces
)

add_subdirectory(Transforms)
