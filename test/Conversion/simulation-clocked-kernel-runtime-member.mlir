// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true}))' | FileCheck %s

// The clock loop runs an activation itself or leaves all of it to the runtime,
// so processes that need the runtime get a kernel of their own. The order of
// processes at one edge is free (IEEE 1800-2023 4.7). A merged process keeps
// its own random stream (18.14); a function that draws nothing needs none.

// CHECK-DAG: simulation.func private @state_a(
// CHECK-DAG: simulation.func private @state_b(
// CHECK: simulation.func private @__talos_clocked_0_1_0(
// CHECK-NOT: simulation.random.state
// CHECK-NOT: source = 11
// CHECK-DAG: simulation.call @pure_fn
// CHECK-DAG: simulation.random.source_enter {{.*}}source = 6
// CHECK-DAG: simulation.random.bounded
// CHECK-DAG: simulation.random.source_enter {{.*}}source = 9
// CHECK-DAG: simulation.call @pick
// CHECK-NOT: simulation.func private @{{bounded|by_call|pure_caller}}
module {
  simulation.design @random_members {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.storage.decl 3 in 0 : i64 design
    simulation.storage.decl 4 in 0 : i64 design
    simulation.storage.decl 5 in 0 : i64 design
    simulation.storage.decl 6 in 0 : i64 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "plain"
    simulation.code_unit.decl 6 in 0 always hierarchy "bounded"
    simulation.code_unit.decl 9 in 0 always hierarchy "by_call"
    simulation.code_unit.decl 11 in 0 always hierarchy "pure_caller"
    simulation.code_unit.decl 12 in 0 always hierarchy "state_a"
    simulation.code_unit.decl 13 in 0 always hierarchy "state_b"
    simulation.code_unit.decl 20 in 0 function hierarchy "pick"
    simulation.code_unit.decl 21 in 0 function hierarchy "pure_fn"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q1 = simulation.context.storage %ctx[1] : !simulation.ref<i64>
      %p1 = simulation.spawn @plain(%ctx, %clk, %q1) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 6 : i64}> : (!simulation.context) -> ()
      %q4 = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      %p4 = simulation.spawn @bounded(%ctx, %clk, %q4) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 9 : i64}> : (!simulation.context) -> ()
      %q7 = simulation.context.storage %ctx[3] : !simulation.ref<i64>
      %p7 = simulation.spawn @by_call(%ctx, %clk, %q7) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 11 : i64}> : (!simulation.context) -> ()
      %q9 = simulation.context.storage %ctx[4] : !simulation.ref<i64>
      %p9 = simulation.spawn @pure_caller(%ctx, %clk, %q9) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 12 : i64}> : (!simulation.context) -> ()
      %q10 = simulation.context.storage %ctx[5] : !simulation.ref<i64>
      %p10 = simulation.spawn @state_a(%ctx, %clk, %q10) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
      simulation.random.reserve_source %ctx <{source = 13 : i64}> : (!simulation.context) -> ()
      %q11 = simulation.context.storage %ctx[6] : !simulation.ref<i64>
      %p11 = simulation.spawn @state_b(%ctx, %clk, %q11) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i64> -> !simulation.process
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
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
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
    simulation.func private @bounded(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %bound = arith.constant 9 : i64
      %draw = simulation.random.bounded %ctx, %bound : (!simulation.context, i64) -> i64
      simulation.nba.enqueue %draw to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }
    // A function draws.
    simulation.func private @by_call(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %draw = simulation.call @pick(%ctx) : (!simulation.context) -> i64
      simulation.nba.enqueue %draw to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }
    simulation.func private @pick(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 20 : i64}> {
      %draw = simulation.random.next %ctx : (!simulation.context) -> i64
      simulation.return %draw : i64
    }
    simulation.func private @pure_caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %old = simulation.ref.load %q : !simulation.ref<i64> -> i64
      %next = simulation.call @pure_fn(%ctx, %old) : (!simulation.context, i64) -> i64
      simulation.nba.enqueue %next to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }
    simulation.func private @pure_fn(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i64 {simulation.capture_kind = 1 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 21 : i64}> {
      %one = arith.constant 1 : i64
      %next = arith.addi %x, %one : i64
      simulation.return %next : i64
    }
    simulation.func private @state_a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %s, %i = simulation.random.state %ctx : (!simulation.context) -> (i64, i64)
      simulation.nba.enqueue %s to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }
    simulation.func private @state_b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i64> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{entry_kind = 3 : i32, code_unit_id = 13 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<i1>
    ^body:
      %s, %i = simulation.random.state %ctx : (!simulation.context) -> (i64, i64)
      simulation.nba.enqueue %s to %q : (i64, !simulation.ref<i64>) -> ()
      cf.br ^wait
    }
  }
}
