// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=read' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=full' | FileCheck %s --check-prefix=READ
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=OFF

// The coverage directory maps serialized scope indices to the exact i64
// coverage IDs. Scope 2 has no coverage identity and occupies no row.
// READ: runtime.design_database = array<i8:
// READ-SAME: 2, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 17, 18, 19, 20, 21, 22, 23, 24,
// READ-SAME: 3, 0, 0, 0, 0, 0, 0, 0, 33, 34, 35, 36, 37, 38, 39, 40,
// OFF: module attributes
// OFF-NOT: runtime.design_database

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @coverage_scopes {
    simulation.scope.decl 3 parent 1 hierarchy "top.annotated" source_definition "leaf" coverage_id 2893323226570760737 vpi_kind 32
    simulation.scope.decl 0 hierarchy "$root"
    simulation.scope.decl 2 parent 1 hierarchy "top.unannotated" source_definition "leaf" vpi_kind 32
    simulation.scope.decl 1 parent 0 hierarchy "top" source_definition "top" coverage_id 1735880461161533969 vpi_kind 32
    simulation.func @root(%ctx: !simulation.context
        {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      simulation.return
    }
  }
}
