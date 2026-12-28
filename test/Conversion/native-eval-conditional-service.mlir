// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=LLVM

// The actor retains the command-line query (IEEE 1800-2023 21.6).
// Neither direct copy nor the probes may query it. Both probes stop
// at the same branch, before staging even the first NBA (4.6).
// CHECK-LABEL: simulation.func @guarded(
// CHECK: simulation.plusarg.test
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0(
// CHECK-NOT: schedule.eval.checkpoint_only
// CHECK-SAME: schedule.process_checkpoint
// CHECK: simulation.nba.enqueue
// CHECK: cf.cond_br
// CHECK-NOT: simulation.plusarg.test
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_two_state
// CHECK: simulation.nba.enqueue
// CHECK-NOT: simulation.plusarg.test
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_path_known
// CHECK: cf.cond_br
// CHECK: arith.constant 2 : i8
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_checkpoint_path
// CHECK: cf.cond_br
// CHECK-DAG: arith.constant 1 : i8
// CHECK-DAG: arith.constant 2 : i8

// LLVM: llvm.call @talos_rt_v1_plusarg_test
// LLVM-LABEL: llvm.func @guarded.__talos_eval_body_0.__talos_two_state_0(
// LLVM-NOT: llvm.call @talos_rt_v1_plusarg_test
// LLVM-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_
// LLVM: llvm.call @talos_rt_v1_scheduler_execute_aot_actor
// LLVM-LABEL: llvm.func @__talos_eval_path_dispatch_v1_
// LLVM: llvm.mlir.addressof @__talos_eval_four_state_fallback_v1_

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @conditional {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "guarded"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @guarded(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @guarded(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      %test = simulation.ref.load %x : !ref -> i1
      simulation.nba.enqueue %test to %q : (i1, !ref) -> ()
      cf.cond_br %test, ^query, ^wait
    ^query:
      %name = simulation.string.literal "log"
      %value = simulation.plusarg.test %ctx, %name : (!ctx, !simulation.string) -> i32
      %bit = arith.trunci %value : i32 to i1
      simulation.nba.enqueue %bit to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
  }
}
