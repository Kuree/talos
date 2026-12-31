// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Cancellation compares with each current destination. Only the blocking
// path can publish inline (IEEE 1800-2023 10.3.3, 28.16, 30.5.1, 30.7).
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
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 3,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 2,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 3,
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    // CHECK-NOT: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 3, {{[^>]*}}deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 3, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 3, {{[^>]*}}deferred = true
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %v = simulation.context.storage %ctx[1] : !ref
      %a = simulation.context.driver %ctx[0] : !drv
      %b = simulation.context.driver %ctx[1] : !drv
      %lo = simulation.context.driver %ctx[2] : !drv
      %hi = simulation.context.driver %ctx[3] : !drv
      %pl = simulation.context.driver %ctx[4] : !drv
      %ph = simulation.context.driver %ctx[5] : !drv
      %one = simulation.logic.constant true, false : !bit
      %m = arith.constant true
      %z = simulation.time.constant 0
      %d = simulation.time.constant 2
      simulation.ref.store_inertial_path %one to %q write %m active %m masks[%m, %m, %m] after[%z, %d, %d] site 1 : 0 group 0 of 1 nonblocking = false : !ref, !bit, i1
      simulation.continuous.update %one to %v after %d site 1 : 1 <{defer_resolution = false, raw_drivers = array<i1: false>}> : !bit to !ref
      simulation.driver.drive_inertial %a = %one after[%d, %d, %d] site 1 : 2 vector = false : !drv, !bit
      simulation.driver.drive_inertial_path %b = %one active %m masks[%m, %m, %m] after[%z, %d, %d] site 1 : 3 group 0 of 1 : !drv, !bit, i1
      simulation.driver.drive_inertial_strength_pair %lo = %one, %hi = %one transition %one after[%d, %d, %d] site 1 : 4 : !drv, !bit, !drv, !bit, !bit
      simulation.driver.drive_inertial_path_strength_pair %pl = %one, %ph = %one transition %one active %m masks[%m, %m, %m] after[%z, %d, %d] site 1 : 5 group 0 of 1 : !drv, !bit, !drv, !bit, !bit, i1
      // Even zero waits for NBA. An on-detect pulse can publish X now
      // despite positive transition delays (30.7.4.1).
      %nba = simulation.context.storage %ctx[2] : !ref
      %pulse = simulation.context.storage %ctx[3] : !ref
      %all = arith.constant 4095 : i12
      simulation.ref.store_inertial_path %one to %nba write %m active %m masks[%m, %m, %m] after[%z, %z, %z] site 1 : 6 group 0 of 1 nonblocking = true : !ref, !bit, i1
      simulation.ref.store_inertial_path %one to %pulse write %m active %m masks[%m, %m, %m] after[%d, %d, %d] site 1 : 7 group 0 of 1 nonblocking = false pulse_transitions %all : i12 <{pulse_on_detect = true, pulse_reject = 0 : i64, pulse_error = 2 : i64}> : !ref, !bit, i1
      simulation.return
    }
  }
}
