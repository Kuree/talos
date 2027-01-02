add_mlir_library(TalosTransforms
  Canonicalize.cpp
  GreedyRewrite.cpp
  SimplifyArith.cpp
  ThreadConstantBranches.cpp

  DEPENDS
  TalosTransformsPassIncGen

  LINK_LIBS PUBLIC
  TalosSupport
  MLIRArithDialect
  MLIRControlFlowDialect
  MLIRControlFlowInterfaces
  MLIRInferIntRangeCommon
  MLIRInferIntRangeInterface
  MLIRIR
  MLIRLLVMDialect
  MLIRPass
  MLIRTransformUtils
)
