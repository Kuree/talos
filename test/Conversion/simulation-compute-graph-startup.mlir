// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A MOS control samples its enable (28.7). Its drain does not drive the
// unrelated variable of the same descriptor number or the adjacent bit.
// At startup, the source can settle before its load (4.9.1).
!ctx = !simulation.context
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
module {
  simulation.design @startup {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !simulation.logic<2> design
    simulation.net.pass.decl 0 in 0 1[0] to 0[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "enable"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "source"

    // CHECK-LABEL: simulation.func @root(
    // CHECK: simulation.spawn @source(
    // CHECK-NEXT: {{.*}}simulation.spawn @enable(
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.spawn @enable(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @source(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func @enable(
    // CHECK-SAME: effect = drive, resource = net, target = descriptor, descriptor = 1, {{[^>]*}}low = 0, width = 1,
    simulation.func @enable(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %s = simulation.context.storage %ctx[0] : !ref
      %e = simulation.ref.load %s : !ref -> !bit
      simulation.net.pass.control 0 = %e : !bit
      simulation.return
    }
    simulation.func @source(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %s = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %enabled = simulation.ref.load %s : !simulation.ref<i1> -> i1
      %bus = simulation.context.net %ctx[1] : !simulation.net<!simulation.logic<2>>
      %high = simulation.net.extract %bus from 1 : !simulation.net<!simulation.logic<2>> -> !simulation.net<!bit>
      %b = simulation.net.read %high : !simulation.net<!bit> -> !bit
      %v = simulation.logic.constant true, false : !bit
      %data = arith.select %enabled, %v, %b : !bit
      %d = simulation.context.storage %ctx[0] : !ref
      simulation.ref.store %data to %d : !bit, !ref
      simulation.return
    }
  }
}
