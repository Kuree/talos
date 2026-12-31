// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// IEEE 1800-2023 4.9.5, 28.8, 28.9. One control can connect several
// pairs of terminals. A delayed MOS contribution samples its source now.
!ctx = !simulation.context
!bit = !simulation.logic<1>
module {
  simulation.design @switches {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.net.decl 3 in 0 : !bit design
    simulation.net.pass.decl 0 in 0 0[0] to 1[0] width 1 reversed = false {controlled = true, control_group = 7 : i64}
    simulation.net.pass.decl 1 in 0 2[0] to 3[0] width 1 reversed = false {controlled = true, control_group = 7 : i64}
    simulation.net.pass.decl 2 in 0 3[0] to 1[0] width 1 reversed = false {controlled = true, directed = true, delayed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "channel"
    simulation.code_unit.decl 3 in 0 initial hierarchy "mos"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.spawn @channel(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @mos(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @channel(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3,
    simulation.func @channel(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 7 = %one : !bit
      simulation.return
    }

    // CHECK-LABEL: simulation.func @mos(
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: deferred = false
    // CHECK-NOT: effect = drive, resource = net, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3,
    // CHECK-SAME: deferred = true, trigger = none>], entry_kind
    simulation.func @mos(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      %d = simulation.time.constant 2
      %z = simulation.time.constant 0
      simulation.net.mos.drive_delayed 2 = %one after[%z, %d, %d] : !bit
      simulation.return
    }
  }
}
