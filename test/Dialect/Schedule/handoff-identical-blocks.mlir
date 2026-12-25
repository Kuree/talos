// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion))' | FileCheck %s

// Two blocks of a process with a handoff (IEEE 1800-2023 4.7) that write the
// same value to different variables stay apart in its eval bodies. One block
// for both would write through a selected reference, which only the runtime
// can do.
// CHECK-LABEL: simulation.func private @source.__talos_eval_body_0(
// CHECK-DAG: %[[X:.*]] = simulation.context.storage %{{.*}}[1]
// CHECK-DAG: %[[Y:.*]] = simulation.context.storage %{{.*}}[2]
// CHECK-DAG: simulation.ref.store %{{.*}} to %[[X]]
// CHECK-DAG: simulation.ref.store %{{.*}} to %[[Y]]
// CHECK-LABEL: simulation.func private @source.__talos_eval_body_1(
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {schedule.native_scheduler = 3 : i32} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "source"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "peer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @source(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @peer(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @source(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %x = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !ref -> i1
      cf.cond_br %v, ^one, ^other
    ^one:
      simulation.ref.store %v to %x : i1, !ref
      cf.br ^cut
    ^other:
      simulation.ref.store %v to %y : i1, !ref
      cf.br ^cut
    ^cut:
      simulation.suspend.delay %now to ^wait <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^wait:
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @peer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      cf.br ^body
    ^body:
      simulation.suspend.any %x, %y edges [0, 0] to ^body : !ref, !ref
    }
  }
}
