// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The noncontext word adapter may have side effects (IEEE 1800-2023
// 35.5.1.3). Only the checkpoint copy may invoke it on this route.
// CHECK-LABEL: llvm.func @guarded.__talos_eval_body_0(
// CHECK-NOT: llvm.call @talos_rt_v1_import_call_words
// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_
// CHECK: llvm.call @talos_rt_v1_import_call_words
// CHECK-LABEL: llvm.func @__talos_eval_path_dispatch_v1_
// CHECK-DAG: llvm.call @guarded.__talos_eval_body_0.__talos_path_known
// CHECK-DAG: llvm.call @guarded.__talos_eval_body_0.__talos_checkpoint_path
// CHECK-DAG: llvm.mlir.addressof @__talos_eval_four_state_fallback_v1_
// CHECK-DAG: llvm.call @guarded.__talos_eval_body_0.__talos_two_state
// CHECK-DAG: llvm.call @guarded.__talos_eval_body_0(

#arg = #dpi.abi<kind = int, direction = input, width = 32, fourState = false, isSigned = true>
#res = #dpi.abi<kind = int, direction = result, width = 32, fourState = false, isSigned = true>
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  native.closed_executable,
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @conditional {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "guarded"
    simulation.code_unit.decl 3 in 0 function hierarchy "sum" {
      dpi.abi_signature = [#arg, #res], dpi.c_identifier = "sum",
      dpi.import, dpi.import_id = 17 : i32, dpi.logical_inputs = 1 : i32
    }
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
      %test = simulation.ref.load %x : !ref -> i1
      cf.cond_br %test, ^import, ^wait
    ^import:
      %v = arith.extui %test : i1 to i32
      %r:2 = simulation.dpi.call "sum" id 17 scope 0 context %ctx : !ctx(%v) <{
        abi_signature = [#arg, #res], is_context = false, is_pure = false,
        is_task = false, source_file = "dpi.sv", source_line = 1 : i32, source_column = 1 : i32
      }> : (i32) -> (i32, !runtime.status)
      simulation.status.check %r#1
      %q = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      simulation.nba.enqueue %r#0 to %q : (i32, !simulation.ref<i32>) -> ()
      cf.br ^wait
    }
  }
}
