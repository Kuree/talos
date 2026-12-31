// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Either control can publish bit 2. The controls are ordered and share
// the subscription, which still names the actual net (4.9.5, 28.8).
// The delayed tap only reaches 3 later. Its return path can publish 2
// again without replacing the immediate publication (28.16).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
module {
  simulation.design @connected {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.net.decl 3 in 0 : !bit design
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false {controlled = true}
    simulation.net.pass.decl 1 in 0 1[0] to 2[0] width 1 reversed = false {controlled = true}
    simulation.net.pass.decl 2 in 0 3[0] to 1[0] width 1 reversed = false {controlled = true, directed = true, delayed = true}
    simulation.net.pass.decl 3 in 0 2[0] to 3[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "b"
    simulation.code_unit.decl 4 in 0 initial hierarchy "sink"

    // CHECK: id = [[A:[0-9]+]], function = @a, block = 0
    // CHECK-NOT: descriptor = 2,
    // CHECK-SAME: id = [[B:[0-9]+]], function = @b, block = 0
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-NOT: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}deferred = true
    // CHECK-SAME: id = [[WAIT:[0-9]+]], function = @sink, block = 0
    // CHECK-NOT: source = [[A]], target = [[WAIT]], kind = sensitivity
    // CHECK-SAME: source = [[A]], target = [[B]], kind = conflict
    // CHECK-NOT: source = [[A]], target = [[WAIT]], kind = sensitivity
    // CHECK-SAME: source = [[B]], target = [[WAIT]], kind = sensitivity, resource = <effect = watch, resource = net, target = descriptor, descriptor = 2,
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @sink(%ctx) : !ctx -> !simulation.process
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
    simulation.func @sink(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %n = simulation.context.net %ctx[2] : !net
      simulation.suspend.change %n to ^exit : !net
    ^exit:
      simulation.return
    }
  }
}
