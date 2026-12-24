// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s

// A process with one wait gets a synchronous eval body. The wait of a repeat
// event control (IEEE 1800-2023 9.4.5) is a second wait, which a function
// cannot hold, so the process that counts keeps its coroutine only.

// CHECK-NOT: @counter.__talos_eval_body
// CHECK: simulation.func{{.*}} @counter(
// CHECK: simulation.suspend.clock_set
// CHECK-NOT: @counter.__talos_eval_body
// CHECK: simulation.func{{.*}} @writer.__talos_eval_body_0(
// CHECK-NOT: @counter.__talos_eval_body

!bit = !simulation.ref<i1>
!int = !simulation.ref<i32>
module attributes {schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @repeat_event {
    simulation.scope.decl 0 hierarchy "t"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.counter"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.writer"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %b = simulation.context.storage %ctx[1] : !int
      %d = simulation.context.storage %ctx[2] : !int
      %c = simulation.spawn @counter(%ctx, %clk, %b) : !simulation.context, !bit, !int -> !simulation.process
      %w = simulation.spawn @writer(%ctx, %clk, %d) : !simulation.context, !bit, !int -> !simulation.process
      simulation.return
    }
    simulation.func @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 1>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %v = simulation.ref.load %b : !int -> i32
      simulation.suspend.clock_set %clk, %v conditions 0 edges [1] indices [-1] site 7 to ^done <{repeat_event}> : !bit, i32
    ^done(%held: i32):
      simulation.ref.store %held to %b : i32, !int
      cf.br ^wait
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %d : i32, !int
      cf.br ^wait
    }
  }
}
