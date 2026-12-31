// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s --implicit-check-not='@snapshot.__talos_eval_body_0.__talos_clean.__talos_checkpoint_path'

// IEEE 1800-2023 16.5.1, 16.9.3 and 13.5.2. The generated closure reads the
// snapshot itself. Only the source process updates its history. The
// unconditional clocked read and packed references have no direct exit.
// CHECK-DAG: simulation.func private @snapshot.__talos_eval_body_0.__talos_clean.__talos_two_state_0(
// CHECK-DAG: simulation.func private @history.__talos_eval_body_0.__talos_clean({{.*}}schedule.process_checkpoint
// CHECK-DAG: simulation.func private @alternate.__talos_eval_body_0.__talos_clean({{.*}}schedule.eval.checkpoint_only
// A separate sampler owns this ring. The read-only branch needs only
// the checked callback, so its direct alternative still has a probe.
// CHECK-DAG: simulation.func private @conditional.__talos_eval_body_0.__talos_clean.__talos_checkpoint_path
// CHECK-DAG: simulation.func private @read.__talos_eval_body_0({{.*}}schedule.eval.checkpoint_only
// CHECK-DAG: simulation.func private @write.__talos_eval_body_0({{.*}}schedule.eval.checkpoint_only

// An aggregate plane that can require a runtime buffer cannot be
// admitted solely because the value operation is pure.
// CHECK-DAG: simulation.func private @wide.__talos_eval_body_0({{.*}}schedule.eval.checkpoint_only

!array = !simulation.unpacked_array<0 : 4096 x i32>
!ctx = !simulation.context
!ref = !simulation.ref<i1>
!arg = !simulation.argument_ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @sample {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.storage.decl 7 in 0 : i32 design
    simulation.storage.decl 8 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "snapshot"
    simulation.code_unit.decl 3 in 0 always hierarchy "history"
    simulation.code_unit.decl 4 in 0 always hierarchy "alternate"
    simulation.code_unit.decl 5 in 0 always hierarchy "read"
    simulation.code_unit.decl 6 in 0 always hierarchy "write"
    simulation.code_unit.decl 7 in 0 always hierarchy "wide"
    simulation.code_unit.decl 8 in 0 always hierarchy "conditional"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @snapshot(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @history(%ctx) : !ctx -> !simulation.process
      %c = simulation.spawn @alternate(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @read(%ctx) : !ctx -> !simulation.process
      %e = simulation.spawn @write(%ctx) : !ctx -> !simulation.process
      %f = simulation.spawn @wide(%ctx) : !ctx -> !simulation.process
      %g = simulation.spawn @conditional(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @snapshot(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %test = simulation.ref.load %x : !ref -> i1
      cf.cond_br %test, ^sample, ^wait
    ^sample:
      %v = simulation.assert.sampled_read %ctx from %x : (!ctx, !ref) -> i1
      %q = simulation.context.storage %ctx[2] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func @history(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %test = simulation.ref.load %x : !ref -> i1
      cf.cond_br %test, ^sample, ^wait
    ^sample:
      %v = simulation.assert.sampled_history %ctx from %test gate %test id 1 depth 1 : (!ctx, i1, i1) -> i1
      %q = simulation.context.storage %ctx[3] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func @alternate(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 2 depth 1 age 0 : (!ctx) -> i1
      %q = simulation.context.storage %ctx[4] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func @conditional(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %test = simulation.ref.load %x : !ref -> i1
      cf.cond_br %test, ^sample, ^wait
    ^sample:
      %v = simulation.assert.clocked_sample_read %ctx id 2 depth 1 age 0 : (!ctx) -> i1
      %q = simulation.context.storage %ctx[8] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func @read(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %a = simulation.argument_ref.from_ref %x : !ref -> !arg
      %v = simulation.argument_ref.load %a : !arg -> i1
      %q = simulation.context.storage %ctx[5] : !ref
      simulation.ref.store %v to %q : i1, !ref
      cf.br ^wait
    }
    simulation.func @write(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %q = simulation.context.storage %ctx[6] : !ref
      %a = simulation.argument_ref.from_ref %q : !ref -> !arg
      %one = arith.constant true
      simulation.argument_ref.store %one to %a : i1, !arg
      cf.br ^wait
    }
    simulation.func @wide(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %x = simulation.context.storage %ctx[1] : !ref
      %bit = simulation.ref.load %x : !ref -> i1
      %i = arith.extui %bit : i1 to i32
      %data = simulation.aggregate.splat %i : (i32) -> !array
      %v = simulation.array.extract_dynamic %data[%i] : (!array, i32) -> i32
      %q = simulation.context.storage %ctx[7] : !simulation.ref<i32>
      simulation.ref.store %v to %q : i32, !simulation.ref<i32>
      cf.br ^wait
    }
  }
}
