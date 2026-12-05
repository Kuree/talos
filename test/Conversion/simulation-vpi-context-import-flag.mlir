// RUN: talos-opt %s --split-input-file --encode-talos-sim-to-bytecode='vpi=full require-bytecode=false' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=FULL
// RUN: talos-opt %s --split-input-file --encode-talos-sim-to-bytecode='vpi=off require-bytecode=false' --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=OFF

// A context import is the one import through which a VPI application may reach
// the model (IEEE 1800-2023 35.5.3, lrm-2023.txt:64303-64308), from inside the
// generated code that calls it. A VPI executable that calls one says so in its
// execution flags, so the runtime counts its generated writers from the start.
// FULL: runtime.execution_flags = #runtime.execution_flags<has_bytecode|has_design_database|vpi_read|vpi_write|publishing_writers|context_imports>
// FULL: runtime.execution_flags = #runtime.execution_flags<has_bytecode|has_design_database|vpi_read|vpi_write|publishing_writers>{{[,}]}}
// OFF: runtime.execution_flags = #runtime.execution_flags<has_bytecode>{{[,}]}}
// OFF: runtime.execution_flags = #runtime.execution_flags<has_bytecode>{{[,}]}}

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @imports {
    simulation.scope.decl 0 hierarchy "imports"
    simulation.code_unit.decl 1 in 0 root_initializer
        hierarchy "imports.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "imports.initial"
    simulation.code_unit.decl 20 in 0 function hierarchy "imports.host" {
      dpi.abi_signature = [],
      dpi.c_identifier = "host",
      dpi.import,
      dpi.import_id = 200 : i32,
      dpi.logical_inputs = 0 : i32
    }

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %initial = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %status = simulation.dpi.call "host" id 200 scope 0
          context %ctx : !simulation.context() <{
            abi_signature = [], is_context = true, is_pure = false,
            is_task = false, source_column = 1 : i32,
            source_file = "context.sv", source_line = 1 : i32
          }> : () -> !runtime.status
      simulation.return
    }
  }
}

// -----

// A noncontext import shall not reach the model through VPI.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @imports {
    simulation.scope.decl 0 hierarchy "imports"
    simulation.code_unit.decl 1 in 0 root_initializer
        hierarchy "imports.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "imports.initial"
    simulation.code_unit.decl 20 in 0 function hierarchy "imports.host" {
      dpi.abi_signature = [],
      dpi.c_identifier = "host",
      dpi.import,
      dpi.import_id = 200 : i32,
      dpi.logical_inputs = 0 : i32
    }

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %initial = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %status = simulation.dpi.call "host" id 200 scope 0
          context %ctx : !simulation.context() <{
            abi_signature = [], is_context = false, is_pure = false,
            is_task = false, source_column = 1 : i32,
            source_file = "noncontext.sv", source_line = 1 : i32
          }> : () -> !runtime.status
      simulation.return
    }
  }
}
