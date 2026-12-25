// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s

// An operation that only the runtime runs, such as $stop (IEEE 1800-2023 20.2)
// or an imported function, runs in the original process. That process does not
// know that the activation is suspended at a handoff, so an actor with a handoff
// gets no eval bodies, whether it has the operation itself or calls a function
// that has it.
// CHECK-LABEL: simulation.func @plain(
// CHECK-SAME: schedule.eval.handoff_bodies
// CHECK-LABEL: simulation.func @direct(
// CHECK-NOT: schedule.eval.handoff_bodies
// CHECK-LABEL: simulation.func @called(
// CHECK-NOT: schedule.eval.handoff_bodies
// CHECK-LABEL: simulation.func @peer(
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "plain"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "direct"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "called"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "peer"
    simulation.code_unit.decl 5 in 0 function hierarchy "check"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @plain(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @direct(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @called(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @peer(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @check(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %level = arith.constant 0 : i32
      simulation.stop %ctx, %level
      simulation.return
    }
    simulation.func @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^wait <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^wait:
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @direct(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      %level = arith.constant 0 : i32
      simulation.stop %ctx, %level
      simulation.suspend.delay %now to ^wait <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^wait:
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @called(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.call @check(%ctx) : (!ctx) -> ()
      simulation.suspend.delay %now to ^wait <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^wait:
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @peer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.change %in to ^body : !ref
    }
  }
}
