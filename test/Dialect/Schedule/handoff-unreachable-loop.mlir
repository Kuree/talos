// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s

// The resumed evaluator folds the entry branch first, then the conditional
// backedge. The add becomes an identity when its step folds to zero.
// CHECK-LABEL: simulation.func @actor(
// CHECK-SAME: schedule.eval.handoff_bodies = [@[[RESUME:[a-zA-Z0-9_.]+]]]
// CHECK: simulation.func private @[[RESUME]](
// CHECK-NOT: cf.
// CHECK-NOT: arith.addi
// CHECK: simulation.return {schedule.eval.handoff_end
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "actor"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "peer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @actor(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @peer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @actor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      simulation.suspend.delay %now to ^resume <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^resume:
      %zero = arith.constant 0 : i32
      %cond = simulation.ref.load %in : !simulation.ref<i1> -> i1
      %delta = arith.subi %zero, %zero : i32
      %later = arith.cmpi eq, %cond, %cond : i1
      %never = arith.constant false
      cf.cond_br %never, ^dead(%zero : i32), ^wait
    ^dead(%i: i32):
      %next = arith.addi %i, %delta : i32
      cf.cond_br %cond, ^step, ^wait
    ^step:
      cf.cond_br %later, ^dead(%next : i32), ^wait
    ^wait:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    simulation.func @peer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^body
    ^body:
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
  }
}
