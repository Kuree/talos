add_mlir_library(TalosTransforms
  Canonicalize.cpp
  GreedyRewrite.cpp
  ThreadConstantBranches.cpp

  DEPENDS
  TalosTransformsPassIncGen

  LINK_LIBS PUBLIC
  TalosSupport
  MLIRControlFlowDialect
  MLIRControlFlowInterfaces
  MLIRIR
  MLIRLLVMDialect
  MLIRPass
  MLIRTransformUtils
)
