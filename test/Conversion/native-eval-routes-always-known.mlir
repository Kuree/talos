// RUN: talos-opt %s --materialize-native-eval-routes | FileCheck %s --implicit-check-not="llvm.func @known(" --implicit-check-not="llvm.func @report("

// The clock loop inlines the dispatcher for a direct activation. When the
// coordinator resumes pending work it shares the out-of-line copy.
// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_[[REPORT:[0-9]+]](%arg1) :
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_[[REPORT]].shared(%arg1) {no_inline} :

// @known and @report use only two-state variables, so that the proofs of their
// two-state copies have no range and always hold (IEEE 1800-2023 6.3.1,
// 6.11.2). The copies replace the originals, which go. @ranged can read X, and
// keeps both bodies and the test that selects one.
// CHECK-LABEL: llvm.func @known.two_state(
// CHECK-LABEL: llvm.func @ranged(
// CHECK-LABEL: llvm.func @ranged.two_state(
// CHECK-LABEL: llvm.func @report.two_state(

// CHECK-LABEL: llvm.func @dispatch(
// CHECK: llvm.call @known.two_state(
// CHECK: llvm.cond_br
// CHECK: llvm.call @ranged.two_state(
// CHECK: llvm.call @__talos_eval_four_state_fallback_v1_{{[0-9]+}}(

// @report has a checkpoint, so that its route stays. The route tests the value
// domain itself: the two arms of the owner go on in the same way, and meet
// before one call.
// CHECK-LABEL: llvm.func @owner(
// CHECK: llvm.cond_br %{{.*}}, ^[[TWO:bb[0-9]+]], ^[[FOUR:bb[0-9]+]]
// CHECK: ^[[TWO]]:
// CHECK-NEXT: llvm.br ^[[CALL:bb[0-9]+]]
// CHECK: ^[[CALL]]:
// CHECK-NEXT: llvm.call @__talos_eval_path_dispatch_v1_[[REPORT]](
// CHECK-NOT: @__talos_eval_path_dispatch_v1_
// CHECK: ^[[FOUR]]:
// CHECK: llvm.store
// CHECK-NEXT: llvm.br ^[[CALL]]

// A caller that does not inline the route calls a shared copy.
// CHECK-LABEL: llvm.func @cold(
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_[[REPORT]].shared(

// One function finishes the activation of every checkpoint.
// CHECK-LABEL: llvm.func @__talos_eval_four_state_fallback_v1_
// CHECK: llvm.call @ranged(
// CHECK: llvm.func @__talos_eval_four_state_fallback_v1_[[REPORT]](
// CHECK: %[[RESULT:.*]] = llvm.call @__talos_eval_checkpoint_body_v1_[[REPORT]](
// CHECK-NEXT: %[[NEXT:.*]] = llvm.call @__talos_eval_finish_checkpoint_v1(%{{.*}}, %[[RESULT]])
// CHECK-NEXT: llvm.return %[[NEXT]]
// CHECK-LABEL: llvm.func @__talos_eval_finish_checkpoint_v1(

// Only the shared copy calls the body out of line. Neither has an arm for the
// four-state body.
// CHECK: llvm.func @__talos_eval_path_dispatch_v1_[[REPORT]]({{.*}}alwaysinline
// CHECK-NOT: @report(
// CHECK: llvm.call @report.two_state(%{{[a-z0-9]+}}) :
// CHECK: llvm.func @__talos_eval_path_dispatch_v1_[[REPORT]].shared(
// CHECK-SAME: passthrough = ["cold", "noinline"]
// CHECK-NOT: alwaysinline
// CHECK-NOT: @report(
// CHECK: llvm.call @report.two_state(%{{[a-z0-9]+}}) {no_inline} :
module attributes {
  schedule.eval.generated, native.closed_executable, runtime.state_bits = 8 : ui64,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  schedule.eval.checkpoint_routes = [#schedule.checkpoint_route<fourState = @report, actor = 3 : i32, continuation = 9 : i32>],
  schedule.eval.path_probe_routes = [#schedule.path_probe_route<twoState = @report.two_state, probe = @report.probe, checkpointProbe = @report.checkpoint_probe>]
} {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<8xi8>) : !llvm.array<8 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<-1> : tensor<8xi8>) : !llvm.array<8 x i8>
  llvm.mlir.global internal @__talos_eval_checkpoint_mutable_state_v1() : !llvm.ptr
  llvm.mlir.global internal @__talos_eval_promotion_latched_v1(0 : i8) : i8
  llvm.mlir.global internal @__talos_eval_checkpoint_callback_v1() : !llvm.ptr
  llvm.mlir.global internal @__talos_eval_checkpoint_actor_v1(0 : i32) : i32
  llvm.mlir.global internal @__talos_eval_checkpoint_continuation_v1(0 : i32) : i32
  llvm.func @talos_rt_v1_scheduler_run_aot_nodes(!llvm.ptr, !llvm.ptr, i32) -> i32 attributes {native.runtime_entry = #native.runtime_entry<scheduler_run_aot_nodes>}
  llvm.func @talos_rt_v1_scheduler_queue_aot_checkpoint(!llvm.ptr, i32, i32, !llvm.ptr) -> i32
  llvm.func @__talos_aot_schedule_run_v1(%state: !llvm.ptr, %ctx: !llvm.ptr) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %direct = llvm.call @report.two_state(%ctx) : (!llvm.ptr) -> i32
    %status = llvm.call @talos_rt_v1_scheduler_run_aot_nodes(%ctx, %ctx, %zero) : (!llvm.ptr, !llvm.ptr, i32) -> i32
    llvm.return %status : i32
  }
  llvm.func @__talos_eval_dispatch_v1(%state: !llvm.ptr, %ctx: !llvm.ptr) -> i32 {
    %status = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.return %status : i32
  }
  llvm.func @known(%ctx: !llvm.ptr) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @known.two_state(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.selected_two_state, schedule.eval.conditionally_two_state, schedule.eval.four_state_source = @known, schedule.eval.local_promotion_ranges = array<i64>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @ranged(%ctx: !llvm.ptr) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @ranged.two_state(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.selected_two_state, schedule.eval.conditionally_two_state, schedule.eval.four_state_source = @ranged, schedule.eval.local_promotion_ranges = array<i64: 0, 8>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @report(%ctx: !llvm.ptr) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @report.two_state(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.selected_two_state, schedule.eval.conditionally_two_state, schedule.eval.four_state_source = @report, schedule.eval.local_promotion_ranges = array<i64>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @report.probe(%ctx: !llvm.ptr) -> i8 {
    %one = llvm.mlir.constant(1 : i8) : i8
    llvm.return %one : i8
  }
  llvm.func @report.checkpoint_probe(%ctx: !llvm.ptr) -> i8 {
    %one = llvm.mlir.constant(1 : i8) : i8
    llvm.return %one : i8
  }
  llvm.func @dispatch(%ctx: !llvm.ptr) -> i32 {
    %a = llvm.call @known(%ctx) : (!llvm.ptr) -> i32
    %b = llvm.call @ranged.two_state(%ctx) : (!llvm.ptr) -> i32
    %c = llvm.add %a, %b : i32
    llvm.return %c : i32
  }
  llvm.func @owner(%ctx: !llvm.ptr, %known: i1, %fallback: !llvm.ptr) -> i32 {
    llvm.cond_br %known, ^two, ^four
  ^two:
    %a = llvm.call @report.two_state(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^done(%a : i32)
  ^four:
    %true = llvm.mlir.constant(true) : i1
    llvm.store %true, %fallback : i1, !llvm.ptr
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^done(%b : i32)
  ^done(%status: i32):
    llvm.return %status : i32
  }
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 {
    %a = llvm.call @report(%ctx) {no_inline} : (!llvm.ptr) -> i32
    llvm.return %a : i32
  }
}
