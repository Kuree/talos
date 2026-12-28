// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule)' | FileCheck %s

// A net read needs its resolved value (IEEE 1800-2023 6.6.1). Even with
// no force, the descriptor of the helper's argument gives no constant
// handle to the load. The caller runs at a checkpoint.
// CHECK-LABEL: simulation.func private @read(
// CHECK: simulation.net.read %arg1
// CHECK-LABEL: simulation.func private @actor.__talos_eval_body_0(
// CHECK-SAME: schedule.eval.checkpoint_only

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!net = !simulation.net<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native.max_inline_ops = 0 : i64,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @captures {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "actor"
    simulation.code_unit.decl 3 in 0 function hierarchy "read"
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
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %n = simulation.context.net %ctx[0] : !net
      %v = simulation.call @read(%ctx, %n) : (!ctx, !net) -> i1
      %q = simulation.context.storage %ctx[1] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func private @read(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %n: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        -> i1 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.net.read %n : !net -> i1
      simulation.return %v : i1
    }
  }
}
