// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

!word = !simulation.logic<2>
!ref = !simulation.ref<!word>
module attributes {schedule.native_scheduler = 2 : i32, llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @staged {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !word design
    simulation.storage.decl 1 in 0 : !word design
    simulation.code_unit.decl 1 in 0 initial hierarchy "staged.writer"
    simulation.code_unit.decl 2 in 0 root_initializer hierarchy "staged.root"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 2 : i64}> {
      %p = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %d = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %v = simulation.ref.load %d : !ref -> !word
      simulation.nba.enqueue %v to %q : (!word, !ref) -> ()
      simulation.return
    }
  }
}
// CHECK-LABEL: llvm.func @writer(
// CHECK: llvm.mlir.addressof @__talos_eval_step_four_state_fallback_v1
// CHECK: llvm.store
// CHECK: llvm.mlir.addressof @__talos_aot_nba_accumulator_0
