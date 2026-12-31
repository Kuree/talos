// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

!ctx = !simulation.context
!bit = !simulation.logic<1>
!net = !simulation.net<!bit>
!ref = !simulation.ref<!bit>
!drv = !simulation.driver<!bit>
!pair = !simulation.logic<2>
!out = !simulation.ref<!pair>
module {
  simulation.design @signals {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !pair design
    simulation.storage.decl 3 in 0 : !pair design
    simulation.storage.decl 4 in 0 : !bit design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.driver.decl 0 in 0 drives 1 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "queries"
    simulation.code_unit.decl 3 in 0 initial hierarchy "paths"

    // The runtime keeps clocking event history (14.10). The initializer
    // never waits on the clock and the query reads only that history.
    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect_summary = []
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %clk = simulation.context.storage %ctx[4] : !ref
      simulation.clocking_output.track posedge %clk width 1 : !ref
      %q = simulation.spawn @queries(%ctx) : !ctx -> !simulation.process
      %p = simulation.spawn @paths(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // A driver query reads the net even without a load of the resolved
    // value. So does %v (IEEE 1800-2023 D.2, 21.2.1.4).
    // CHECK-LABEL: simulation.func @queries(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-NOT: descriptor = 4,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = read, resource = net, target = descriptor, descriptor = 2,
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: trigger = none>], entry_kind
    simulation.func @queries(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %clk = simulation.context.storage %ctx[4] : !ref
      %event = simulation.clocking_block_event.pending posedge %clk width 1 descriptors [4] : !ref
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      simulation.ref.copy %a to %b : !ref
      %net = simulation.context.net %ctx[0] : !net
      %counts:5 = simulation.net.count_drivers %net : !net
      %drv = simulation.context.driver %ctx[0] : !drv
      %raw = simulation.driver.read %drv : !drv -> !bit
      %other = simulation.context.net %ctx[2] : !net
      %fd = arith.constant 1 : i32
      %format = simulation.bytes.constant "%v"
      simulation.display %ctx to %fd(%format, %raw, %other) newline = true radix = <decimal> flags = [0, 2048] : !simulation.bytes, !bit, !net
      simulation.return
    }

    // Only bit 1 follows the module path. Bit 0 publishes immediately
    // or goes through an NBA commit (30.4, 30.5, 10.4.1, 10.4.2).
    // CHECK-LABEL: simulation.func @paths(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}width = 2, dynamic = false, deferred = false
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 3, {{[^>]*}}width = 2, dynamic = false, deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 1, dynamic = false, deferred = false
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 1, width = 1, dynamic = false, deferred = true
    // CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 3, formal = 0, low = 1, width = 1, dynamic = false, deferred = true
    // CHECK-SAME: effect = nba, resource = storage, target = descriptor, descriptor = 3, formal = 0, low = 0, width = 1, dynamic = false, deferred = false
    simulation.func @paths(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %x = simulation.context.storage %ctx[2] : !out
      %y = simulation.context.storage %ctx[3] : !out
      %v = simulation.logic.constant 3 : i2, 0 : i2 : !pair
      %both = arith.constant 3 : i2
      %high = arith.constant 2 : i2
      %d = simulation.time.constant 2
      simulation.ref.store_inertial_path %v to %x write %both active %high masks[%high, %high, %high] after[%d, %d, %d] site 1 : 0 group 0 of 1 nonblocking = false : !out, !pair, i2
      simulation.ref.store_inertial_path %v to %y write %both active %high masks[%high, %high, %high] after[%d, %d, %d] site 2 : 0 group 0 of 1 nonblocking = true : !out, !pair, i2
      simulation.return
    }
  }
}
