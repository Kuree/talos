// RUN: talos-opt %s --materialize-native-eval-group-bodies --split-input-file --verify-diagnostics | FileCheck %s

// A callback has no caller to enter its managed scope (6.16).
// CHECK-LABEL: llvm.func @cold(
// CHECK: llvm.call @talos_rt_v1_gc_eval_lane_acquire
// CHECK: llvm.call @talos_rt_v1_gc_eval_lane_release
module attributes {schedule.eval.generated} {
  llvm.func @talos_rt_v1_gc_current_lane(!llvm.ptr) -> !llvm.ptr
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.checkpoint_only} {
    %lane = llvm.call @talos_rt_v1_gc_current_lane(%ctx) : (!llvm.ptr) -> !llvm.ptr
    %ok = llvm.mlir.constant(0 : i32) : i32
    llvm.return %ok : i32
  }
}

// -----

// The closed set must also be followed when deciding which callers
// provide a lane. A coordinator enters none.
module attributes {schedule.eval.generated} {
  llvm.func @talos_rt_v1_gc_current_lane(!llvm.ptr) -> !llvm.ptr
  llvm.func @root(%fn: !llvm.ptr, %ctx: !llvm.ptr) attributes {schedule.eval.call_closure_root} {
    llvm.call %fn(%ctx) {schedule.eval.allowed_callees = [@leaf]} : !llvm.ptr, (!llvm.ptr) -> ()
    llvm.return
  }
  llvm.func @leaf(%ctx: !llvm.ptr) {
    // expected-error @+1 {{generated eval hot closure calls runtime symbol talos_rt_v1_gc_current_lane}}
    %lane = llvm.call @talos_rt_v1_gc_current_lane(%ctx) : (!llvm.ptr) -> !llvm.ptr
    llvm.return
  }
}
