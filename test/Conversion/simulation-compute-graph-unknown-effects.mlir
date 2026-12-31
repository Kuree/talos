// RUN: talos-opt %s --allow-unregistered-dialect --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// These are ordinary process bodies outside the DPI export closure. Unknown
// targets still have a direction. An absent interface guarantees neither.
!ctx = !simulation.context
module {
  simulation.design @fallback {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "query"
    simulation.code_unit.decl 3 in 0 initial hierarchy "opaque"
    simulation.code_unit.decl 4 in 0 initial hierarchy "monitor"
    simulation.code_unit.decl 5 in 0 initial hierarchy "unbound"
    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect_summary = []
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      simulation.monitor.control false
      %self = simulation.process.current
      simulation.monitor.register %self
      %a = simulation.spawn @query(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @opaque(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @unbound(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @monitor(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @query(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown, {{[^>]+}}>], entry_kind
    simulation.func @query(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %s = simulation.string.literal "VDD"
      %v = simulation.supply.read %ctx %s
      simulation.return
    }

    // An unresolved control can sample and publish any terminal (4.9.5).
    // CHECK-LABEL: simulation.func @unbound(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown
    // CHECK-SAME: effect = write, resource = unknown, target = unknown, {{[^>]+}}>], entry_kind
    simulation.func @unbound(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.net.pass.control 0 = %one : !simulation.logic<1>
      simulation.return
    }

    // CHECK-LABEL: simulation.func @opaque(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown
    // CHECK-SAME: effect = write, resource = unknown, target = unknown
    simulation.func @opaque(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      "other.opaque"() : () -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func @monitor(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown
    // CHECK-SAME: effect = write, resource = unknown, target = unknown
    simulation.func @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      simulation.monitor.control true
      simulation.return
    }
  }
}
