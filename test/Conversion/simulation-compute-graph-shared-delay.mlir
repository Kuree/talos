// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Both controls publish the connected nets, whose delay is read at run time
// (4.9.5, 28.8, 28.16). One control owns the publications, as with a constant
// delay, but each of them calls the evaluator of net 2. The directed switch
// lets nothing reach the evaluator of net 3.
!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
module {
  simulation.design @connected {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.net.decl 3 in 0 : !bit design <{propagation_delays = array<i64: 0, 0, 0>}>
    simulation.net.pass.decl 0 in 0 0[0] to 2[0] width 1 reversed = false {controlled = true}
    simulation.net.pass.decl 1 in 0 1[0] to 2[0] width 1 reversed = false {controlled = true}
    simulation.net.pass.decl 2 in 0 2[0] to 3[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "b"
    simulation.code_unit.decl 4 in 0 observer hierarchy "near"
    simulation.code_unit.decl 5 in 0 observer hierarchy "far"

    // CHECK: function = @a, block = 0
    // CHECK-NOT: function = @b
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-NOT: effect = drive, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-NOT: effect = drive, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: function = @b, block = 0
    // CHECK-NOT: resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1,
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %n = simulation.context.net %ctx[2] : !net
      %m = simulation.context.net %ctx[3] : !net
      simulation.net.attach_delay_evaluator %ctx, %n using @near id 4 : !net
      simulation.net.attach_delay_evaluator %ctx, %m using @far id 5 : !net
      %a = simulation.spawn @a(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 0 = %one : !bit
      simulation.return
    }
    simulation.func @b(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 1 = %one : !bit
      simulation.return
    }
    simulation.func private @near(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 4 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
    simulation.func private @far(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 5 : i64, entry_kind = 14 : i32}> {
      %a = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %t = simulation.ref.load %a : !simulation.ref<i32> -> i32
      %v = arith.extui %t : i32 to i192
      simulation.return %v : i192
    }
  }
}
