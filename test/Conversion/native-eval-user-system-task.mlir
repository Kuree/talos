// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' | FileCheck %s

// The source actor retains the call and its complete activation executes at
// the runtime checkpoint, where calltf can access design state and callbacks.
// CHECK-LABEL: simulation.func @actor(
// CHECK: simulation.vpi.user_system_task {{.*}} slot 0
// CHECK-LABEL: simulation.func private @actor.__talos_eval_body_0(
// CHECK-SAME: schedule.eval.checkpoint_only

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @user_system_task {
    simulation.scope.decl 0
    simulation.scope.decl 1 parent 0 hierarchy "top" vpi_kind 32
    simulation.storage.decl 0 in 1 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 1 always hierarchy "actor"
    simulation.vpi_call.decl @call id 1 in 2 scope 1 type 57 name "$poke" <{user_task_slot = 0 : i32}>
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.spawn @actor(%ctx, %clk) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @actor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                           %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^body <{site = #schedule.continuation<id = 1>}> : !ref
    ^body:
      simulation.vpi.user_system_task %ctx slot 0
      cf.br ^wait
    }
  }
}
