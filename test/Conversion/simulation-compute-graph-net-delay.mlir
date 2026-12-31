// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A driver change samples a net's delay expression (28.16). An NBA
// updating the delay cannot become visible before that read (4.4.2.4).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
!drv = !simulation.driver<!bit>
module {
  simulation.design @dynamic_delay {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.net.decl 0 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "drive"
    simulation.code_unit.decl 3 in 0 observer hierarchy "delay"

    // CHECK: function = @drive, block = 0,
    // CHECK-SAME: effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect_summary = []
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %net = simulation.context.net %ctx[0] : !net
      simulation.net.attach_delay_evaluator %ctx, %net using @delay id 3 : !net
      %p = simulation.spawn @drive(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @drive(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    simulation.func @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %drv = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant true, false : !bit
      simulation.driver.drive_delayed_net %drv = %one : !drv, !bit
      simulation.return
    }

    simulation.func private @delay(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
      %d = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %ticks = simulation.ref.load %d : !simulation.ref<i32> -> i32
      %delays = arith.extui %ticks : i32 to i192
      simulation.return %delays : i192
    }
  }
}
