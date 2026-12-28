// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The formatter itself selects the checkpoint, even without a display
// (IEEE 1800-2023 21.3.3). Only the checked copy formats into the GC lane.
// CHECK-LABEL: llvm.func @guarded.__talos_eval_body_0(
// CHECK-NOT: llvm.call @talos_rt_v1_{{string_output|scheduler_time|string_scan}}
// CHECK-LABEL: llvm.func @guarded.__talos_eval_body_0.__talos_two_state_
// CHECK-NOT: llvm.call @talos_rt_v1_{{string_output|scheduler_time|string_scan}}
// CHECK-LABEL: llvm.func @guarded.__talos_eval_body_0.__talos_path_known_
// CHECK: llvm.mlir.constant(2 : i8)
// CHECK-NOT: llvm.call @talos_rt_v1_string_output
// CHECK-LABEL: llvm.func @guarded.__talos_eval_body_0.__talos_checkpoint_path_
// CHECK: llvm.mlir.constant(2 : i8)
// CHECK-NOT: llvm.call @talos_rt_v1_string_output
// CHECK-LABEL: llvm.func @__talos_eval_checkpoint_body_v1_
// CHECK-SAME: (%[[CTX:.*]]: !llvm.ptr) -> i32
// CHECK-SAME: schedule.eval.checkpoint_only
// CHECK-DAG: %[[LANE:.*]] = llvm.call @talos_rt_v1_gc_eval_lane_acquire
// CHECK-DAG: %[[SCAN:.*]] = llvm.call @talos_rt_v1_string_scan_field(%[[LANE]],
// CHECK-DAG: llvm.call @talos_rt_v1_scheduler_time
// CHECK-DAG: %[[A:.*]] = llvm.call @talos_rt_v1_string_output_fields(%[[CTX]],
// CHECK-DAG: %[[B:.*]] = llvm.call @talos_rt_v1_string_output_format(%[[CTX]],
// CHECK-DAG: llvm.return %[[SCAN]] : i32
// CHECK-DAG: llvm.return %[[A]] : i32
// CHECK-DAG: llvm.return %[[B]] : i32
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_
// CHECK: llvm.call @__talos_eval_checkpoint_body_v1_

!ctx = !simulation.context
!ref = !simulation.ref<i1>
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
    simulation.storage.decl 3 in 0 : i1 design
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
      %test = simulation.ref.load %x : !ref -> i1
      cf.cond_br %test, ^format, ^other
    ^other:
      %scan = simulation.context.storage %ctx[3] : !ref
      %take = simulation.ref.load %scan : !ref -> i1
      cf.cond_br %take, ^field, ^wait
    ^format:
      %s = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.string>
      %now = simulation.time.now %ctx
      %fmt = simulation.bytes.constant "%0d-%0h"
      %a = simulation.string.output_format %ctx(%fmt, %test, %test)
          radix = <decimal> flags = [32, 0, 0] : !simulation.bytes, i1, i1
      simulation.ref.store %a to %s : !simulation.string, !simulation.ref<!simulation.string>
      %timed = simulation.bytes.constant "%t"
      %b = simulation.string.output_format %ctx(%timed, %now)
          radix = <decimal> flags = [32, 0] : !simulation.bytes, i64
      simulation.ref.store %b to %s : !simulation.string, !simulation.ref<!simulation.string>
      cf.br ^wait
    ^field:
      %r = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.string>
      %str = simulation.ref.load %r : !simulation.ref<!simulation.string> -> !simulation.string
      %zero = arith.constant 0 : i32
      %word, %end, %ok = simulation.string.scan_field %str, %zero
          <{prefix = "", specifier = 115 : i32, width = 0 : i64}> :
          (!simulation.string, i32) -> (!simulation.string, i32, i32)
      simulation.ref.store %word to %r : !simulation.string, !simulation.ref<!simulation.string>
      cf.br ^wait
    }
  }
}
