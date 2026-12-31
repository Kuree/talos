// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s

// The same block event calls an ordinary sampler in Active and a checked
// sampler in Postponed. A registration by a third process serves both.
!ctx = !simulation.context
!h = !simulation.covergroup_handle<@G>
!obs = !simulation.observer<i1>
module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design hierarchy "top.v"
    simulation.covergroup.decl @G schema 1 debug "G"
    simulation.code_unit.decl 1 in 0 observer hierarchy "sample"
    simulation.code_unit.decl 2 in 0 initial hierarchy "arm"
    simulation.code_unit.decl 3 in 0 initial hierarchy "report"
    // CHECK-LABEL: simulation.func private @sample(
    // CHECK-NOT: check_postponed
    // CHECK: simulation.ref.store
    // CHECK-LABEL: simulation.func private @sample.__private(
    // CHECK: simulation.check_postponed {{.*}}changes 'top.v' during covergroup sampling
    // CHECK-NEXT: simulation.ref.store
    simulation.func private @sample(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                                    %g: !h {simulation.capture_kind = 1 : i32}) -> i1
        <{code_unit_id = 1 : i64, entry_kind = 14 : i32}>
        attributes {simulation.covergroup_block_event_sample_evaluator} {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %one = arith.constant true
      simulation.ref.store %one to %v : i1, !simulation.ref<i1>
      simulation.return %one : i1
    }
    simulation.func @arm(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                         %g: !h {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      // CHECK: simulation.observer.bind @sample.__private
      // CHECK: simulation.covergroup.block_event.register {{.*}}target_ids = array<i64: [[ID:[0-9]+]]>
      // CHECK: simulation.covergroup.block_event.register {{.*}}target_ids = array<i64: 42>
      %s = simulation.observer.bind @sample values(%g : !h) captures 1 : !obs
      simulation.covergroup.block_event.register %ctx, %g, %s <{event_kinds = array<i32: 0>, target_ids = array<i64: 42>}> : (!ctx, !h, !obs) -> ()
      simulation.return
    }
    simulation.func @report(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
      // CHECK: simulation.covergroup.block_event.fire {{.*}}target_id = [[ID]] :
      simulation.covergroup.block_event.fire %ctx <{event_kind = #simulation.block_event_kind<begin>, target_id = 42 : i64}> : (!ctx) -> ()
      simulation.return
    }
  }
}
