// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The selection is dynamic. Each checkpoint reads the current signals
// synchronously (IEEE 1800-2023 21.7.1.3-4, 21.7.3.3).
!ctx = !simulation.context
module {
  // A file name or control alone cannot select any signals.
  simulation.design @empty {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "empty"
    // CHECK-LABEL: simulation.func @empty(
    // CHECK-SAME: effect_summary = []
    simulation.func @empty(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %path = simulation.string.literal ""
      %zero = arith.constant 0 : i64
      simulation.dump.all %ctx : (!ctx) -> ()
      simulation.dump.control %ctx <{enabled = true}> : (!ctx) -> ()
      simulation.dump.ports_control %ctx, %path, %zero <{action = 2 : i32}> : (!ctx, !simulation.string, i64) -> ()
      simulation.return
    }
  }
  simulation.design @checkpoints {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "all"
    simulation.code_unit.decl 3 in 0 initial hierarchy "on"
    simulation.code_unit.decl 4 in 0 initial hierarchy "ports"

    // EVCD limit and flush act on the session and its existing buffer
    // even with live selections (21.7.3.4-5).
    // CHECK-LABEL: simulation.func @root(
    // CHECK-SAME: effect_summary = []
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %zero = arith.constant 0 : i64
      %scope = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %zero, %scope : (!ctx, i64, !simulation.bytes) -> ()
      %path = simulation.string.literal "example.evcd"
      %top = simulation.string.literal ""
      %scale = arith.constant -9 : i32
      simulation.dump.ports %ctx, %path, %scale, %top : (!ctx, !simulation.string, i32, !simulation.string) -> ()
      simulation.dump.ports_control %ctx, %path, %zero <{action = 3 : i32}> : (!ctx, !simulation.string, i64) -> ()
      simulation.dump.ports_control %ctx, %path, %zero <{action = 4 : i32}> : (!ctx, !simulation.string, i64) -> ()
      %a = simulation.spawn @all(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @on(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @ports(%ctx) : !ctx -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func @all(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown, {{[^>]*}}deferred = false, trigger = none>]
    simulation.func @all(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.dump.all %ctx : (!ctx) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func @on(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown, {{[^>]*}}deferred = false, trigger = none>]
    simulation.func @on(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      simulation.dump.control %ctx <{enabled = true}> : (!ctx) -> ()
      simulation.return
    }

    // CHECK-LABEL: simulation.func @ports(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown, {{[^>]*}}deferred = false, trigger = none>]
    simulation.func @ports(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %path = simulation.string.literal ""
      %zero = arith.constant 0 : i64
      simulation.dump.ports_control %ctx, %path, %zero <{action = 2 : i32}> : (!ctx, !simulation.string, i64) -> ()
      simulation.return
    }
  }

  // A checkpoint of one variable cannot inspect unrelated signals (21.7.1.4).
  simulation.design @named {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i1 design hierarchy "top.clk"
    simulation.storage.decl 1 in 0 : i1 design hierarchy "top.s"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "named"
    // CHECK-LABEL: simulation.func @named(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 1, {{[^>]*}}>]
    simulation.func @named(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %zero = arith.constant 0 : i64
      %scope = simulation.bytes.constant "top.s"
      simulation.dump.vars %ctx, %zero, %scope : (!ctx, i64, !simulation.bytes) -> ()
      simulation.dump.all %ctx : (!ctx) -> ()
      simulation.return
    }
  }
}
