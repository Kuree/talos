add_mlir_library(TalosDialectTransforms
  FinalizeTalosAST.cpp

  DEPENDS
  TalosDialectPassIncGen

  LINK_LIBS PUBLIC
  TalosIR
  MLIRIR
  MLIRPass
)
