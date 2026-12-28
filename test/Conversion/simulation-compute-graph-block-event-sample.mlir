// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A covergroup with a block event samples its coverpoints when the function
// starts or ends, before the caller goes on (IEEE 1800-2023 19.3). Which
// covergroups exist is known only at run time, so each caller may read and
// write any variable, also through a function that calls itself.

!ctx = !simulation.context
module {
  simulation.design @block_event_sample {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "direct"
    simulation.code_unit.decl 3 in 0 initial hierarchy "recursive"
    simulation.code_unit.decl 4 in 0 initial hierarchy "plain"
    simulation.code_unit.decl 10 in 0 function hierarchy "sampled"
    simulation.code_unit.decl 11 in 0 function hierarchy "again"
    simulation.code_unit.decl 12 in 0 function hierarchy "quiet"

    // CHECK: simulation.func private @direct(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = {{[a-z_]+}}, target = unknown
    // CHECK-SAME: #schedule.effect<effect = write, resource = {{[a-z_]+}}, target = unknown
    // CHECK-SAME: entry_kind = 1
    simulation.func private @direct(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.call @sampled(%ctx) : (!ctx) -> ()
      simulation.return
    }

    // CHECK: simulation.func private @recursive(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = {{[a-z_]+}}, target = unknown
    // CHECK-SAME: #schedule.effect<effect = write, resource = {{[a-z_]+}}, target = unknown
    // CHECK-SAME: entry_kind = 1
    simulation.func private @recursive(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %true = arith.constant true
      simulation.call @again(%ctx, %true) : (!ctx, i1) -> ()
      simulation.return
    }

    // CHECK: simulation.func private @plain(
    // CHECK-SAME: effect_summary = [], entry_kind = 1
    simulation.func private @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      simulation.call @quiet(%ctx) : (!ctx) -> ()
      simulation.return
    }

    simulation.func private @sampled(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> {
      simulation.covergroup.block_event.fire %ctx <{event_kind = #simulation.block_event_kind<begin>, target_id = 10 : i64}> : (!ctx) -> ()
      simulation.return
    }

    simulation.func private @again(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %more: i1 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      simulation.covergroup.block_event.fire %ctx <{event_kind = #simulation.block_event_kind<begin>, target_id = 11 : i64}> : (!ctx) -> ()
      cf.cond_br %more, ^call, ^done
    ^call:
      %false = arith.constant false
      simulation.call @again(%ctx, %false) : (!ctx, i1) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }

    simulation.func private @quiet(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 12 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }

    simulation.func @__talos_root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %p0 = simulation.spawn @direct(%ctx) : !ctx -> !simulation.process
      %p1 = simulation.spawn @recursive(%ctx) : !ctx -> !simulation.process
      %p2 = simulation.spawn @plain(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
  }
}
