// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' | FileCheck %s

// The enable query reads the current state at the start of the attempt.
// Each mutation needs a checkpoint, including one in a separate function
// (IEEE 1800-2023 20.11).
// CHECK-LABEL: simulation.func private @control(
// CHECK: simulation.assert.control.dynamic
// CHECK-LABEL: simulation.func private @actor.__talos_eval_body_0(
// CHECK-SAME: schedule.eval.checkpoint_only
// CHECK-LABEL: simulation.func private @change.__talos_eval_body_0(
// CHECK-SAME: schedule.eval.checkpoint_only
// CHECK-LABEL: simulation.func private @query.__talos_eval_body_0(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK: simulation.assert.enabled

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native.max_inline_ops = 0 : i64,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @controls {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design

    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "actor"
    simulation.code_unit.decl 3 in 0 function hierarchy "control"
    simulation.code_unit.decl 4 in 0 always hierarchy "change"
    simulation.code_unit.decl 5 in 0 always hierarchy "query"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.spawn @actor(%ctx, %clk) : !ctx, !ref -> !simulation.process
      %c = simulation.spawn @change(%ctx, %clk) : !ctx, !ref -> !simulation.process
      %q = simulation.spawn @query(%ctx, %clk) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @control(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %action: i32 {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.assert.control.dynamic %ctx action %action assertion 1
      simulation.return
    }
    simulation.func @actor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      simulation.assert.control %ctx action <off> assertion 1
      cf.br ^wait
    }
    simulation.func @change(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %on = arith.constant 3 : i32
      simulation.call @control(%ctx, %on) : (!ctx, i32) -> ()
      cf.br ^wait
    }
    simulation.func @query(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.assert.enabled %ctx assertion 1
      %q = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
  }
}
