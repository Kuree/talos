//===- Passes.td - Talos dialect transformation passes ----*- tablegen -*-===//

#ifndef TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_TD
#define TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_TD

include "mlir/Pass/PassBase.td"

def FinalizeTalosASTPass : Pass<"finalize-talos-ast", "mlir::ModuleOp"> {
  let summary = "Prune uninstantiated AST subtrees and reject unresolved errors";
  let description = [{
    Finalizes an imported `talos.sv` semantic AST in place before lowering:
    erases inactive generate branches and uninstantiated checking instances,
    strips opt-in bind and configuration provenance attributes, and rejects any
    surviving error type or invalid semantic sentinel.
  }];
  let dependentDialects = [
    "talos::ir::TalosDialect"
  ];
}

#endif // TALOS_DIALECT_TALOS_TRANSFORMS_PASSES_TD
