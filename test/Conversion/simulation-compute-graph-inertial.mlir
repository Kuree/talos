// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

!ctx = !simulation.context
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!drv = !simulation.driver<!bit>
module {
  simulation.design @inertial {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : !bit design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.net.decl 3 in 0 : !bit design
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.driver.decl 1 in 0 drives 1 : !bit design
    simulation.driver.decl 2 in 0 drives 2 : !bit design
    simulation.driver.decl 3 in 0 drives 2 : !bit design
    simulation.driver.decl 4 in 0 drives 3 : !bit design
    simulation.driver.decl 5 in 0 drives 3 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"

    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 2,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 2,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 3,
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    // CHECK-NOT: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}deferred = true
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %src = simulation.context.storage %ctx[3] : !ref
      simulation.timing_path.procedural.register %ctx, %q inputs(%src) site 1 <{
        condition_group = 0 : i32, condition_kind = 0 : i32,
        delays = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        edge_identifier = 0 : i32, edge_sensitive = false, full = true,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>,
        pulse_reject = array<i64: 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2>
      }> : !ref, !ref
      %v = simulation.context.storage %ctx[1] : !ref
      %a = simulation.context.driver %ctx[0] : !drv
      %b = simulation.context.driver %ctx[1] : !drv
      %lo = simulation.context.driver %ctx[2] : !drv
      %hi = simulation.context.driver %ctx[3] : !drv
      %pl = simulation.context.driver %ctx[4] : !drv
      %ph = simulation.context.driver %ctx[5] : !drv
      %one = simulation.logic.constant true, false : !bit
      %d = simulation.time.constant 2
      simulation.ref.store_procedural_path %one to %q site 1 nonblocking = false : !ref, !bit
      simulation.continuous.update %one to %v after %d site 1 : 1 <{defer_resolution = false, raw_drivers = array<i1: false>}> : !bit to !ref
      simulation.driver.drive_inertial %a = %one after[%d, %d, %d] site 1 : 2 vector = false : !drv, !bit
      simulation.driver.drive_delayed_net %b = %one : !drv, !bit
      simulation.driver.drive_inertial_strength_pair %lo = %one, %hi = %one transition %one after[%d, %d, %d] site 1 : 4 : !drv, !bit, !drv, !bit, !bit
      simulation.driver.drive_delayed_net %pl = %one <{defer_resolution = true}> : !drv, !bit
      simulation.driver.drive_delayed_net %ph = %one : !drv, !bit
      %nba = simulation.context.storage %ctx[2] : !ref
      simulation.ref.store_procedural_path %one to %nba site 2 nonblocking = true : !ref, !bit
      simulation.return
    }
  }
}
