// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s

// IEEE 1800-2023 9.6.2: a disable ends a named block by resuming its process
// at the continuation of the block's control boundary, which only the
// process's coroutine has. An always procedure whose activation holds such a
// block keeps its coroutine instead of an eval body, a synchronous function,
// which cannot hold the boundary; one without a disableable block still gets
// its eval body.

// CHECK-NOT: @breaks.__talos_eval_body
// CHECK: simulation.func private @plain.__talos_eval_body
// CHECK-NOT: @breaks.__talos_eval_body

!clk = !simulation.ref<i1>
!word = !simulation.ref<i32>
module attributes {schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @boundary {
    simulation.scope.decl 0 hierarchy "t"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.plain"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.breaks"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clk
      %a = simulation.context.storage %ctx[1] : !word
      %b = simulation.context.storage %ctx[2] : !word
      %p = simulation.spawn @plain(%ctx, %clk, %a) : !simulation.context, !clk, !word -> !simulation.process
      %q = simulation.spawn @breaks(%ctx, %clk, %b) : !simulation.context, !clk, !word -> !simulation.process
      simulation.return
    }
    simulation.func @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 1>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !clk
    ^body:
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %a : i32, !word
      cf.br ^wait
    }
    simulation.func @breaks(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !clk
    ^body:
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^after body ^block
    ^after:
      cf.br ^wait
    ^block:
      %two = arith.constant 2 : i32
      simulation.ref.store %two to %b : i32, !word
      simulation.control.disable 1 activation %activation
      cf.br ^after
    }
  }
}
