// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=off' | FileCheck %s

// The last reader of the published copy is gone. Its private history has
// no other effect (IEEE 1800-2023 4.3, 16.9.3).
// CHECK-LABEL: simulation.design @dead
// CHECK-NOT: simulation.time_step.notify
// CHECK-NOT: simulation.spawn
// CHECK-NOT: simulation.assert.clocked_sample_update

!bit = !simulation.ref<i1>
module {
  simulation.design @dead {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "publish"
    simulation.code_unit.decl 3 in 0 always hierarchy "history" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %step = simulation.context.storage %ctx[0] : !bit
      %copy = simulation.context.storage %ctx[1] : !bit
      %clk = simulation.context.storage %ctx[2] : !bit
      simulation.time_step.notify %step : !bit
      %p = simulation.spawn @publish(%ctx, %step, %copy) : !simulation.context, !bit, !bit -> !simulation.process
      %h = simulation.spawn @history(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      simulation.return
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %copy: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^publish : !bit
    ^publish:
      %v = simulation.assert.clocked_sample_read %ctx id 7 depth 1 age 0 strictly_prior : (!simulation.context) -> i1
      simulation.ref.store %v to %copy : i1, !bit
      cf.br ^wait
    }
    simulation.func private @history(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %clk : (!simulation.context, !bit) -> i1
      %true = arith.constant true
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 7 depth 1 : (!simulation.context, i1, i1) -> ()
      cf.br ^wait
    }
  }
}
