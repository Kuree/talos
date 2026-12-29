// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures,convert-simulation-to-native-schedule,prepare-native-managed-roots,schedule-mark-clean-native-nba,schedule-specialize-native-eval)' | FileCheck %s

// The process alone writes %len on a path that needs a runtime service.
// The other path can stage %q in the generated queue. The path probe
// chooses before either assignment executes (4.6, 10.4.2).
// CHECK-LABEL: simulation.func @guarded(
// CHECK: simulation.nba.enqueue
// CHECK: simulation.string.output_format
// CHECK: simulation.ref.store
// CHECK: simulation.nba.enqueue
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0(
// CHECK-SAME: schedule.eval.ordered_nba_queue
// CHECK-SAME: schedule.process_checkpoint
// CHECK: simulation.nba.enqueue
// CHECK-NOT: simulation.string.output_format
// CHECK-LABEL: simulation.func private @guarded.__talos_eval_body_0.__talos_clean.__talos_checkpoint_path
// CHECK: arith.constant 2 : i8

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!str = !simulation.ref<!simulation.string>
module attributes {
  simulation.gc_polled,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @conditional {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !simulation.string design
    simulation.storage.decl 3 in 0 : i32 design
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
      %q = simulation.context.storage %ctx[1] : !ref
      %test = simulation.ref.load %q : !ref -> i1
      %one = arith.constant 1 : i1
      %next = arith.xori %test, %one : i1
      simulation.nba.enqueue %next to %q : (i1, !ref) -> ()
      cf.cond_br %test, ^format, ^wait
    ^format:
      %s = simulation.context.storage %ctx[2] : !str
      %fmt = simulation.bytes.constant "%0d"
      %a = simulation.string.output_format %ctx(%fmt, %test)
          radix = <decimal> flags = [32, 0] : !simulation.bytes, i1
      simulation.ref.store %a to %s : !simulation.string, !str
      %len = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %wide = simulation.string.length %a : (!simulation.string) -> i64
      %n = arith.trunci %wide : i64 to i32
      simulation.nba.enqueue %n to %len : (i32, !simulation.ref<i32>) -> ()
      cf.br ^wait
    }
  }
}
