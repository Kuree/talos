// RUN: talos-opt %s --split-input-file \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),encode-talos-sim-to-bytecode{vpi=full})' \
// RUN:   | FileCheck %s

// An uncalled export whose return variable is awaited still certifies
// publishing writers because no context import can enter it from C.
// CHECK: runtime.execution_flags = #runtime.execution_flags<{{.*}}publishing_writers
module attributes {
  dpi.has_exports,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @uncalled_export {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.a"
    simulation.storage.decl 1 in 0 : i32 static hierarchy "top.ex.ex" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.watcher"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @watcher(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      %ret = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      cf.br ^wait
    ^wait:
      simulation.suspend.change %ret to ^wait : !simulation.ref<i32>
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 1 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>]
    } {
      %c9 = arith.constant 9 : i32
      %ret = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      simulation.ref.store %c9 to %ret : i32, !simulation.ref<i32>
      simulation.return %c9 : i32
    }
  }
}

// -----

// A reachable export with bounded storage writes still certifies publishing
// writers and marks only its written descriptors in the reflection database.
// CHECK: runtime.execution_flags = #runtime.execution_flags<{{.*}}publishing_writers
module attributes {
  dpi.has_exports,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @bounded_export {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.g"
    simulation.storage.decl 1 in 0 : i32 design hierarchy "top.a"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.host"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "fetch" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "top.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32 <{
      code_unit_id = 3 : i64, entry_kind = 8 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 1 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = [#dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>]
    } {
      %c5 = arith.constant 5 : i32
      %g = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      simulation.ref.store %c5 to %g : i32, !simulation.ref<i32>
      simulation.return %c5 : i32
    }
  }
}

// -----

// A reachable suspending export task remains unbounded and clears publishing
// writers across the design.
// CHECK: runtime.execution_flags = #runtime.execution_flags<
// CHECK-NOT: publishing_writers
// CHECK-SAME: >
module attributes {
  dpi.has_exports,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @suspending_export {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.g"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.host"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.ex"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p = simulation.spawn @host(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @host(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %c = simulation.dpi.call "fetch" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "top.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }
    simulation.func @ex(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{
      code_unit_id = 3 : i64, entry_kind = 12 : i32
    }> attributes {
      dpi.export,
      dpi.c_identifier = "ex", dpi.export_id = 1 : i32, dpi.scope_id = 0 : i64,
      dpi.logical_inputs = 0 : i32,
      dpi.abi_signature = []
    } {
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^done
    ^done:
      simulation.return
    }
  }
}
