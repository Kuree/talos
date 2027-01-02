//===- Passes.td - Dialect-independent optimization passes --*- tablegen -*-===//

#ifndef TALOS_TRANSFORMS_PASSES
#define TALOS_TRANSFORMS_PASSES

include "mlir/Pass/PassBase.td"

def TalosCanonicalizePass : Pass<"talos-canonicalize"> {
  let summary = "Canonicalize reachable operations";
  let description = [{
    MLIR's canonicalizer, except that it skips the operations of unreachable
    blocks, whose values can depend on themselves (see GreedyRewrite.h), and
    includes Talos's poison-free `arith` boolean identities. Identical blocks
    do not merge: that would turn references to different storage into block
    arguments.
  }];
  let options = [
    Option<"topDown", "top-down", "bool", /*default=*/"true",
           "Seed the worklist in general top-down order">
  ];
}

def TalosSimplifyArithPass : Pass<"talos-simplify-arith"> {
  let summary = "Simplify poison-free i1 and bitwise arith expressions";
  let description = [{
    Applies i1 select-to-logic, i1/extended comparison, absorption, complement
    absorption, and De Morgan identities on `arith` operations under Talos's
    poison-free total-arithmetic invariant (IEEE 1800-2023 operators produce no
    poison). Kept out of `TalosSimulationDialect::getCanonicalizationPatterns`
    so upstream `--canonicalize` remains sound on arbitrary `arith` IR.
  }];
  let dependentDialects = ["mlir::arith::ArithDialect"];
}

def TalosThreadConstantBranchesPass
    : Pass<"talos-thread-constant-branches"> {
  let summary = "Branch past blocks that only test constant block arguments";
  let description = [{
    A predicate answered on several paths merges its answers in block
    arguments. When a block holds nothing but a branch whose operands are its
    arguments or values defined elsewhere, every incoming edge whose operands
    decide the branch goes straight to the chosen successor, with that
    successor's operands taken from the edge. A block every edge bypasses is
    left unreachable for the canonicalizer. Works on any terminator that
    implements `BranchOpInterface::getSuccessorForOperands`, and on
    `llvm.cond_br`.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

#endif // TALOS_TRANSFORMS_PASSES
