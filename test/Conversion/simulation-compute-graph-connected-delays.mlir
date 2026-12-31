// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Both a drive and a driver NBA can reach the first evaluator over a
// switch. Neither can invoke the other network's evaluator (4.9.5, 28.16).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
!drv = !simulation.driver<!bit>
module {
  simulation.design @connected {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.net.decl 2 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "drive"
    simulation.code_unit.decl 3 in 0 observer hierarchy "near"
    simulation.code_unit.decl 4 in 0 observer hierarchy "far"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stage"

    // CHECK: function = @drive, block = 0,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1,
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.context.net %ctx[1] : !net
      %b = simulation.context.net %ctx[2] : !net
      simulation.net.attach_delay_evaluator %ctx, %a using @near id 3 : !net
      simulation.net.attach_delay_evaluator %ctx, %b using @far id 4 : !net
      %p = simulation.spawn @drive(%ctx) : !ctx -> !simulation.process
      %q = simulation.spawn @stage(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @drive(
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1,
    simulation.func @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %d = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant true, false : !bit
      simulation.driver.drive %d = %one : !drv, !bit
      simulation.return
    }

    // CHECK-LABEL: simulation.func @stage(
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = nba, resource = net, target = descriptor, descriptor = 0,
    simulation.func @stage(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> {
      %d = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant true, false : !bit
      simulation.nba.enqueue %one to %d : (!bit, !drv) -> ()
      simulation.return
    }

    simulation.func private @near(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
    simulation.func private @far(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 4 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
  }
}
