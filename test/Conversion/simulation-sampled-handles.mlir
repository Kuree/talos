// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' | FileCheck %s

!ctx = !simulation.context
!c = !simulation.class_handle<@C>
!vi = !simulation.virtual_interface<"I", "">
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.class.decl @C id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.storage.decl 0 in 0 : !c design
    simulation.storage.decl 1 in 0 : !vi design
    simulation.code_unit.decl 1 in 0 always hierarchy "top"
    simulation.code_unit.decl 2 in 0 function hierarchy "test"
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %h = simulation.context.storage %ctx[0] : !simulation.ref<!c>
      %v = simulation.context.storage %ctx[1] : !simulation.ref<!vi>
      // CHECK-LABEL: simulation.func @top(
      // CHECK: simulation.class.null
      // CHECK: simulation.virtual_interface.null
      %a = simulation.assert.sampled_default %ctx from %h : (!ctx, !simulation.ref<!c>) -> !c
      %b = simulation.assert.sampled_default %ctx from %v : (!ctx, !simulation.ref<!vi>) -> !vi
      %f = simulation.call @test(%ctx) {simulation.reads_sampled_defaults} : (!ctx) -> i1
      simulation.return
    }
    simulation.func @test(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %h = simulation.context.storage %ctx[0] : !simulation.ref<!c>
      %v = simulation.context.storage %ctx[1] : !simulation.ref<!vi>
      %a = simulation.ref.load %h : !simulation.ref<!c> -> !c
      %b = simulation.ref.load %v : !simulation.ref<!vi> -> !vi
      %e = simulation.context.event %ctx[0] : !simulation.event
      %t = simulation.event.triggered %e
      simulation.return %t : i1
    }
    // CHECK-LABEL: simulation.func private @test.$sample_default(
    // CHECK: simulation.class.null
    // CHECK: simulation.virtual_interface.null
    // CHECK: %[[NO:.*]] = arith.constant false
    // CHECK: simulation.return %[[NO]]
  }
}
