// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// Generated code draws from the random stream of the process that the draw
// belongs to (IEEE 1800-2023 18.14): with one call for each operation, and with
// a pair of calls around a function that draws. A process in a merged kernel is
// named by its source, any other process by its actor slot.

// CHECK-LABEL: llvm.func @unfused_draws.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_actor_seed(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_actor_next(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_actor_bounded(%arg0,
// CHECK-NOT: llvm.call @talos_rt_v1_random_{{next|bounded|seed}}(
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @unfused_call.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_actor_enter(%arg0,
// CHECK-NEXT: llvm.call @pick.__talos_two_state_0(%arg0)
// CHECK: llvm.call @talos_rt_v1_random_actor_leave(%arg0,
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @__talos_clocked_0_1_0.__talos_eval_body_0.__talos_two_state_0(
// CHECK: llvm.call @talos_rt_v1_random_source_enter(%arg0,
// CHECK: llvm.call @pick.__talos_two_state_0(%arg0)
// CHECK: llvm.call @talos_rt_v1_random_source_leave(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_source_seed(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_source_next(%arg0,
// CHECK: llvm.call @talos_rt_v1_random_source_bounded(%arg0,
// CHECK-NOT: llvm.call @talos_rt_v1_random_actor_
// CHECK: llvm.return

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @actor_source_random {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.storage.decl 3 in 0 : i64 design
    simulation.storage.decl 4 in 0 : i64 design
    simulation.storage.decl 5 in 0 : i64 design
    simulation.storage.decl 6 in 0 : i64 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "plain"
    simulation.code_unit.decl 4 in 0 always hierarchy "fused_draws"
    simulation.code_unit.decl 7 in 0 always hierarchy "fused_call"
    simulation.code_unit.decl 8 in 0 always hierarchy "unfused_draws"
    simulation.code_unit.decl 9 in 0 always hierarchy "unfused_call"
    simulation.code_unit.decl 20 in 0 function hierarchy "pick"

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %rst = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q2 = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      %p2 = simulation.spawn @plain(%ctx, %clk, %q2) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 4 : i64}> : (!simulation.context) -> ()
      %q3 = simulation.context.storage %ctx[3] : !simulation.ref<i64>
      %p3 = simulation.spawn @fused_draws(%ctx, %clk, %q3) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 7 : i64}> : (!simulation.context) -> ()
      %q6 = simulation.context.storage %ctx[4] : !simulation.ref<i64>
      %p6 = simulation.spawn @fused_call(%ctx, %clk, %q6) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      %q7 = simulation.context.storage %ctx[5] : !simulation.ref<i64>
      %p7 = simulation.spawn @unfused_draws(%ctx, %clk, %q7) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      %q8 = simulation.context.storage %ctx[6] : !simulation.ref<i64>
      %p8 = simulation.spawn @unfused_call(%ctx, %clk, %rst, %q8) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.return
    }

    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %half = simulation.time.constant 5
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }

    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %old = simulation.ref.load %q : !simulation.ref<i64> -> i64
      %one = arith.constant 1 : i64
      %next = arith.addi %old, %one : i64
      simulation.nba.enqueue %next to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }

    simulation.func private @fused_draws(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %seed = arith.constant 17 : i64
      simulation.random.seed %ctx, %seed : (!simulation.context, i64) -> ()
      %a = simulation.random.next %ctx : (!simulation.context) -> i64
      %b = simulation.random.bounded %ctx, %seed : (!simulation.context, i64) -> i64
      %sum = arith.addi %a, %b : i64
      simulation.nba.enqueue %sum to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }

    simulation.func private @fused_call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %draw = simulation.call @pick(%ctx) : (!simulation.context) -> i64
      simulation.nba.enqueue %draw to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }

    simulation.func private @unfused_draws(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %seed = arith.constant 23 : i64
      simulation.random.seed %ctx, %seed : (!simulation.context, i64) -> ()
      %a = simulation.random.next %ctx : (!simulation.context) -> i64
      %bound = arith.constant 11 : i64
      %b = simulation.random.bounded %ctx, %bound : (!simulation.context, i64) -> i64
      %sum = arith.addi %a, %b : i64
      simulation.nba.enqueue %sum to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }

    simulation.func private @unfused_call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.any %clk, %rst edges [1, 1] to ^body : !simulation.ref<i1>, !simulation.ref<i1>
    ^body:
      %draw = simulation.call @pick(%ctx) : (!simulation.context) -> i64
      simulation.nba.enqueue %draw to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }

    simulation.func private @pick(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 20 : i64}> {
      %draw = simulation.random.next %ctx : (!simulation.context) -> i64
      simulation.return %draw : i64
    }
  }
}
