add_mlir_library(TalosTransforms
  Canonicalize.cpp
  GreedyRewrite.cpp
  ThreadConstantBranches.cpp

  DEPENDS
  TalosTransformsPassIncGen

  LINK_LIBS PUBLIC
  TalosSimulationIR
  MLIRControlFlowDialect
  MLIRControlFlowInterfaces
  MLIRIR
  MLIRLLVMDialect
  MLIRPass
  MLIRTransformUtils
)
