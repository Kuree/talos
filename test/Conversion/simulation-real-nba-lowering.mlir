// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 6.12, 9.4.2: watched scalar real/shortreal NBAs lower to
// talos_rt_v1_scheduler_real_nba and watched real-bearing aggregate NBAs lower
// to ONE talos_rt_v1_scheduler_real_aggregate_nba call with a compact constant
// span table. An integer-only NBA to a struct with an unwritten real sibling,
// or a whole-struct NBA whose real field is unwatched, keeps static NBA
// specialization alongside plain integer roots (three static roots).
// CHECK-DAG: llvm.func @talos_rt_v1_scheduler_real_nba
// CHECK-DAG: llvm.func @talos_rt_v1_scheduler_real_aggregate_nba
// CHECK-DAG: llvm.mlir.global internal constant @__talos_real_spans_{{[0-9]+}}({{.*}}) {{.*}} : !llvm.array<1 x struct<(i64, i64, i32, i16, i16)>>
// CHECK-DAG: llvm.mlir.global internal constant @__talos_aot_nba_roots_v1() {{.*}} : !llvm.array<3 x struct<
// CHECK-LABEL: llvm.func @writer.__talos_coro_ramp(
// CHECK: llvm.call @talos_rt_v1_scheduler_real_nba
// CHECK: llvm.call @talos_rt_v1_scheduler_real_nba
// CHECK: llvm.call @talos_rt_v1_scheduler_real_aggregate_nba
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_real_aggregate_nba
// CHECK-LABEL: llvm.func @writer.__talos_native_requirements(

!clk = !simulation.ref<i1>
!r64 = !simulation.ref<f64>
!r32 = !simulation.ref<f32>
!reg = !simulation.ref<i8>
!pair = !simulation.unpacked_struct<[
  #simulation.field<name = "r", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "a", type = i32, ordinal = 1, packedOffset = 0>
]>
!pair_ref = !simulation.ref<!pair>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, schedule.native_scheduler = 3 : i32} {
  simulation.design @real_nba {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : f64 design
    simulation.storage.decl 2 in 0 : f32 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : !pair design
    simulation.storage.decl 5 in 0 : !pair design
    simulation.storage.decl 6 in 0 : !pair design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_ff hierarchy "writer"
    simulation.code_unit.decl 3 in 0 always hierarchy "watcher"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !clk
      %r = simulation.context.storage %ctx[1] : !r64
      %s = simulation.context.storage %ctx[2] : !r32
      %k = simulation.context.storage %ctx[3] : !reg
      %p = simulation.context.storage %ctx[4] : !pair_ref
      %q = simulation.context.storage %ctx[5] : !pair_ref
      %u = simulation.context.storage %ctx[6] : !pair_ref
      %p0 = simulation.spawn @writer(%ctx, %c, %r, %s, %k, %p, %q, %u) : !simulation.context, !clk, !r64, !r32, !reg, !pair_ref, !pair_ref, !pair_ref -> !simulation.process
      %p1 = simulation.spawn @watcher(%ctx, %r, %s, %k, %p, %q, %u) : !simulation.context, !r64, !r32, !reg, !pair_ref, !pair_ref, !pair_ref -> !simulation.process
      simulation.return
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %c: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %r: !r64 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %s: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %k: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %p: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %q: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %u: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 5 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^assign : !clk
    ^assign:
      %n0 = arith.constant -0.0 : f64
      %n1 = arith.constant -0.0 : f32
      simulation.nba.enqueue %n0 to %r : (f64, !r64) -> ()
      simulation.nba.enqueue %n1 to %s : (f32, !r32) -> ()
      %pv = simulation.ref.load %p : !pair_ref -> !pair
      simulation.nba.enqueue %pv to %p : (!pair, !pair_ref) -> ()
      %uv = simulation.ref.load %u : !pair_ref -> !pair
      simulation.nba.enqueue %uv to %u : (!pair, !pair_ref) -> ()
      %v = simulation.ref.load %k : !reg -> i8
      %one = arith.constant 1 : i8
      %next = arith.addi %v, %one : i8
      simulation.nba.enqueue %next to %k : (i8, !reg) -> ()
      %qa = simulation.ref.subelement %q[[1]] : !pair_ref -> !simulation.ref<i32>
      %qv = simulation.ref.load %qa : !simulation.ref<i32> -> i32
      %one32 = arith.constant 1 : i32
      %qnext = arith.addi %qv, %one32 : i32
      simulation.nba.enqueue %qnext to %qa : (i32, !simulation.ref<i32>) -> ()
      cf.br ^wait
    }
    simulation.func private @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %r: !r64 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %s: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %k: !reg {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %p: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %q: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %u: !pair_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %ua = simulation.ref.subelement %u[[1]] : !pair_ref -> !simulation.ref<i32>
      cf.br ^wait
    ^wait:
      simulation.suspend.any %r, %s, %p, %ua edges [0, 0, 0, 0] to ^seen : !r64, !r32, !pair_ref, !simulation.ref<i32>
    ^seen:
      %v = simulation.ref.load %k : !reg -> i8
      %rv = simulation.ref.load %r : !r64 -> f64
      %sv = simulation.ref.load %s : !r32 -> f32
      %pv = simulation.ref.load %p : !pair_ref -> !pair
      %qv = simulation.ref.load %q : !pair_ref -> !pair
      %uv = simulation.ref.load %u : !pair_ref -> !pair
      cf.br ^wait
    }
  }
}
