// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The change result depends on the old resolution. Overrides can preserve
// bits and release consults the underlying drivers (6.6.1, 10.6.1-2).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!net = !simulation.net<!bit>
!drv = !simulation.driver<!bit>
module {
  simulation.design @replace {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design <{propagation_delays = array<i64: 2, 2, 2>}>
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"

    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = write, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %d = simulation.context.driver %ctx[0] : !drv
      %n = simulation.context.net %ctx[1] : !net
      %p = simulation.process.current
      %one = simulation.logic.constant true, false : !bit
      %changed = simulation.driver.drive_changed %d = %one : !drv, !bit
      simulation.override %a = %one assign true : !ref, !bit
      simulation.dynamic_override %b = %one owner %p assign false claim true : !ref, !bit
      simulation.release_override %n assign false : !net
      simulation.return
    }
  }
}
