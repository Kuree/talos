// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-set-module-attributes{attrs="{native.check_wakeups}"},simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines,materialize-runtime-byte-globals)' | FileCheck %s --check-prefix=OFF

// --debug-check-wakeups learns of each assignment by <= before any code merges
// it with another one (IEEE 1800-2023 4.6(b), 9.4.2), and where the signals
// hold reals. Without the option no code does that.
// CHECK-LABEL: llvm.func @writer.__talos_table_body(
// CHECK-COUNT-2: llvm.call @talos_rt_v1_context_note_nba_capture(
// CHECK-NOT: llvm.call @talos_rt_v1_context_note_nba_capture(
// Storage 1 holds one real, and storage 2 holds three.
// CHECK: %[[WIDTH1:.*]] = llvm.mlir.constant(64 : i32)
// CHECK-NEXT: %[[COUNT1:.*]] = llvm.mlir.constant(1 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_context_note_reals({{.*}}, %[[WIDTH1]], %[[COUNT1]])
// CHECK: %[[WIDTH2:.*]] = llvm.mlir.constant(64 : i32)
// CHECK-NEXT: %[[COUNT2:.*]] = llvm.mlir.constant(3 : i64)
// CHECK-NEXT: llvm.call @talos_rt_v1_context_note_reals({{.*}}, %[[WIDTH2]], %[[COUNT2]])
// CHECK-NOT: llvm.call @talos_rt_v1_context_note_reals(

// OFF-LABEL: llvm.func @writer.__talos_table_body(
// OFF-NOT: note_nba_capture
// OFF-NOT: note_reals

!r = !simulation.ref<i8>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, schedule.native_scheduler = 3 : i32} {
  simulation.design @notes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : f64 design
    simulation.storage.decl 2 in 0 : !simulation.unpacked_array<0 : 2 x f64> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %r = simulation.context.storage %ctx[0] : !r
      %p = simulation.spawn @writer(%ctx, %r) : !simulation.context, !r -> !simulation.process
      simulation.return
    }
    simulation.func private @writer(%arg0: !simulation.context {simulation.capture_kind = 0 : i32}, %arg1: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %a = arith.constant 1 : i8
      %b = arith.constant 0 : i8
      simulation.nba.enqueue %a to %arg1 : (i8, !r) -> ()
      simulation.nba.enqueue %b to %arg1 : (i8, !r) -> ()
      simulation.suspend.change %arg1 to ^bb1 : !r
    ^bb1:
      simulation.return
    }
  }
}
