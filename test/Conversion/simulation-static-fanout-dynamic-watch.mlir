// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 9.4.2.2, 25.9: a wait on a dynamically selected handle over a
// finite candidate set keeps the static fanout plan, emitting runtime-routed
// TALOS_RT_FANOUT_DYNAMIC_WATCH (bit 5 = 32; 36 with SUPPRESS_ACTIVE_SELF) rows
// for each candidate while keeping static watches (4) untagged. A dynamic edge
// watch keeps its full dynamic range width (4 bits) rather than narrowing to 1.
// CHECK: llvm.mlir.global internal constant @__talos_aot_static_fanout_v1(
// CHECK-SAME: [1 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 0 : i32, {{[0-9]+}} : i32, 4 : i32, 0, 1,
// CHECK-SAME: [2 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 0 : i32, {{[0-9]+}} : i32, 36 : i32, 0, 32,
// CHECK-SAME: [3 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 0 : i32, {{[0-9]+}} : i32, 36 : i32, 0, 32,
// CHECK-SAME: [5 : i32, {{[0-9]+}} : i32, {{[0-9]+}} : i32, 1 : i32, {{[0-9]+}} : i32, 36 : i32, 0, 4,

!bits4 = !simulation.unpacked_array<0 : 3 x i1>
module attributes {llvm.data_layout = "e-m:e-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128", native.closed_executable, native.optimization_level = 2 : i32, schedule.native_scheduler = 0 : i32} {
  simulation.design @dynamic_watch_fanout {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : !bits4 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.code_unit.decl 10 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 11 in 0 always hierarchy "driver"
    simulation.code_unit.decl 12 in 0 always hierarchy "watcher"
    simulation.code_unit.decl 13 in 0 always hierarchy "edge_watcher"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 10 : i64}> {
      %sel = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %a = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %b = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %y = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %arr = simulation.context.storage %ctx[4] : !simulation.ref<!bits4>
      %idx = simulation.context.storage %ctx[5] : !simulation.ref<i32>
      %p0 = simulation.spawn @driver(%ctx, %sel, %a, %b) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32>, !simulation.ref<i32> -> !simulation.process
      %p1 = simulation.spawn @watcher(%ctx, %sel, %a, %b, %y) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i32>, !simulation.ref<i32>, !simulation.ref<i32> -> !simulation.process
      %p2 = simulation.spawn @edge_watcher(%ctx, %arr, %idx, %y) : !simulation.context, !simulation.ref<!bits4>, !simulation.ref<i32>, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func private @driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %sel: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      cf.br ^wait
    ^wait:
      %five = simulation.time.constant 5
      simulation.suspend.delay %five to ^step
    ^step:
      %old = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %one = arith.constant 1 : i32
      %next = arith.addi %old, %one : i32
      simulation.ref.store %next to %a : i32, !simulation.ref<i32>
      simulation.ref.store %next to %b : i32, !simulation.ref<i32>
      %s = simulation.ref.load %sel : !simulation.ref<i1> -> i1
      %t = arith.constant true
      %ns = arith.xori %s, %t : i1
      simulation.ref.store %ns to %sel : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %sel: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      cf.br ^wait
    ^wait:
      %cond = simulation.ref.load %sel : !simulation.ref<i1> -> i1
      %picked = arith.select %cond, %a, %b : !simulation.ref<i32>
      simulation.suspend.any %sel, %picked edges [0, 0] to ^body {schedule.procedural_event_wait} : !simulation.ref<i1>, !simulation.ref<i32>
    ^body:
      %cond2 = simulation.ref.load %sel : !simulation.ref<i1> -> i1
      %picked2 = arith.select %cond2, %a, %b : !simulation.ref<i32>
      %v = simulation.ref.load %picked2 : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %y : i32, !simulation.ref<i32>
      cf.br ^wait
    }
    simulation.func private @edge_watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %arr: !simulation.ref<!bits4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %idx: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %y: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 13 : i64}> {
      cf.br ^wait
    ^wait:
      %i = simulation.ref.load %idx : !simulation.ref<i32> -> i32
      %el = simulation.ref.array_element %arr[%i] : (!simulation.ref<!bits4>, i32) -> !simulation.ref<i1>
      simulation.suspend.edge posedge %el to ^body {schedule.procedural_event_wait} : !simulation.ref<i1>
    ^body:
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %y : i32, !simulation.ref<i32>
      cf.br ^wait
    }
  }
}
