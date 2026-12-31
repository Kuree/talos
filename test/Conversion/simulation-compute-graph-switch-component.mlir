// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A zero turn-on delay can wake the waiter through both a port and
// another switch. A subsequent driver change takes the same route
// (IEEE 1800-2023 4.9.5, 28.8, 28.16).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!bus = !simulation.logic<2>
!drv = !simulation.driver<!bit>
!net = !simulation.net<!bit>
module {
  simulation.design @component {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bus design
    simulation.net.decl 3 in 0 : !bus design
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false {controlled = true}
    simulation.net.connect.decl 0 in 0 1[0] to 2[0] width 1 reversed = false
    simulation.net.pass.decl 1 in 0 2[0] to 3[1] width 2 reversed = true
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "control"
    simulation.code_unit.decl 3 in 0 initial hierarchy "drive"
    simulation.code_unit.decl 4 in 0 initial hierarchy "waiter"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stage"

    // CHECK: id = [[CONTROL:[0-9]+]], function = @control, block = 0
    // CHECK-SAME: id = [[DRIVE:[0-9]+]], function = @drive, block = 0
    // CHECK-SAME: id = [[WAIT:[0-9]+]], function = @waiter, block = 0
    // CHECK-SAME: #schedule.nba_commit<id = [[COMMIT:[0-9]+]],
    // CHECK-SAME: source = [[CONTROL]], target = [[WAIT]], kind = sensitivity
    // CHECK-SAME: source = [[DRIVE]], target = [[WAIT]], kind = sensitivity
    // CHECK-SAME: source = [[COMMIT]], target = [[WAIT]], kind = nba_activate
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.spawn @control(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @drive(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @waiter(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @stage(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @control(
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 3,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}low = 1, width = 1, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}low = 1, width = 1, {{[^>]*}}deferred = true
    simulation.func @control(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      %now = simulation.time.constant 0
      %later = simulation.time.constant 2
      simulation.net.pass.control_delayed 0 = %one after[%now, %later, %now] : !bit
      simulation.return
    }

    // CHECK-LABEL: simulation.func @drive(
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}low = 1, width = 1, {{[^>]*}}deferred = false
    simulation.func @drive(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %d = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant true, false : !bit
      simulation.driver.drive %d = %one : !drv, !bit
      simulation.return
    }

    // One site commits to driver 0. Its resolution also reaches net 3.
    simulation.func @stage(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> {
      %d = simulation.context.driver %ctx[0] : !drv
      %one = simulation.logic.constant true, false : !bit
      simulation.nba.enqueue %one to %d : (!bit, !drv) -> ()
      simulation.return
    }

    simulation.func @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %bus = simulation.context.net %ctx[3] : !simulation.net<!bus>
      %n = simulation.net.extract %bus from 1 : !simulation.net<!bus> -> !net
      simulation.suspend.edge posedge %n to ^hit : !net
    ^hit:
      simulation.return
    }
  }
}
