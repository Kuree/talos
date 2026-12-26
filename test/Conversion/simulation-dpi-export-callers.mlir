// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.closed_executable}"},simulation.design(talos-sim-build-compute-graph{vpi=off}),talos-sim-materialize-dpi-exports,convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=CLOSED
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.closed_executable}"},simulation.design(talos-sim-build-compute-graph{vpi=off}),talos-sim-materialize-dpi-exports,encode-talos-sim-to-bytecode{vpi=off require-bytecode=true},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=CLOSED
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off}),talos-sim-materialize-dpi-exports,convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=HOST
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.closed_executable}"},simulation.design(talos-sim-build-compute-graph{vpi=off}),talos-sim-materialize-dpi-exports,encode-talos-sim-to-bytecode{vpi=read},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=HOST

// An unused declaration and a noncontext call cannot establish a DPI call
// chain (IEEE 1800-2023 35.5.3). The C wrapper still checks for an active
// import. A host or a readable embedded database keeps every export callable.
// CLOSED: runtime.execution_flags = #runtime.execution_flags<{{.*}}dpi_exports|unreachable_dpi_exports>
// CLOSED: llvm.func @enter(
// CLOSED: llvm.call @talos_rt_v1_export_call_guarded
// HOST-COUNT-2: runtime.execution_flags = #runtime.execution_flags<{{(has_bytecode\|has_design_database\|vpi_read\|)?}}dpi_exports>
!ctx = !simulation.context
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", dpi.has_exports} {
  simulation.design @noncontext {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.enter"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.unused" {
      dpi.import, dpi.context, dpi.c_identifier = "unused", dpi.import_id = 3 : i32,
      dpi.abi_signature = [], dpi.logical_inputs = 0 : i32
    }
    simulation.func @root(%c: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.dpi.call "plain" id 1 scope 0 context %c : !ctx()
          <{abi_signature = [], is_context = false, is_pure = false, is_task = false,
            source_column = 1 : i32, source_file = "a.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @body(%c: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {dpi.export, dpi.c_identifier = "enter", dpi.scope_id = 0 : i64,
                    dpi.export_id = 2 : i32, dpi.abi_signature = [], dpi.logical_inputs = 0 : i32} {
      simulation.return
    }
  }
}

// -----

// A context call from a different scope can select the export with svSetScope.
// CLOSED: runtime.execution_flags = #runtime.execution_flags<{{(has_bytecode\|require_bytecode\|)?}}dpi_exports>
!ctx = !simulation.context
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", dpi.has_exports} {
  simulation.design @nested {
    simulation.scope.decl 0 hierarchy "top"
    simulation.scope.decl 1 parent 0 hierarchy "top.child"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.enter"
    simulation.func @root(%c: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.dpi.call "relay" id 1 scope 1 context %c : !ctx()
          <{abi_signature = [], is_context = true, is_pure = false, is_task = false,
            source_column = 1 : i32, source_file = "a.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @body(%c: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {dpi.export, dpi.c_identifier = "enter", dpi.scope_id = 0 : i64,
                    dpi.export_id = 2 : i32, dpi.abi_signature = [], dpi.logical_inputs = 0 : i32} {
      simulation.return
    }
  }
}
