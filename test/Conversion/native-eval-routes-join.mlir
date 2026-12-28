// RUN: talos-opt %s --materialize-native-eval-routes | FileCheck %s

// Join before the first call and keep each subsequent call exactly once.
// This includes calls of the same dispatcher and of a different one.
// CHECK-LABEL: llvm.func @repeated(
// CHECK: llvm.cond_br %{{.*}}, ^[[TWO:bb[0-9]+]], ^[[FOUR:bb[0-9]+]]
// CHECK: ^[[TWO]]:
// CHECK-NEXT: llvm.br ^[[CALL:bb[0-9]+]]
// CHECK: ^[[CALL]]:
// CHECK-COUNT-10: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NOT: llvm.call
// CHECK: ^[[FOUR]]:
// CHECK-NEXT: llvm.mlir.constant
// CHECK-NEXT: llvm.store
// CHECK-NEXT: llvm.br ^[[CALL]]
// CHECK-NOT: llvm.call
// CHECK-LABEL: llvm.func @two_routes(
// CHECK: ^{{bb[0-9]+}}:
// CHECK-NEXT: llvm.br ^[[CALL:bb[0-9]+]]
// CHECK: ^[[CALL]]:
// CHECK-NEXT: %[[A:[0-9]+]] = llvm.call @__talos_eval_path_dispatch_v1_0(
// CHECK-NEXT: llvm.br ^[[TAIL:bb[0-9]+]](%[[A]] : i32)
// CHECK: ^[[TAIL]](%[[ARG:[0-9]+]]: i32):
// CHECK-NEXT: %[[B:[0-9]+]] = llvm.call @__talos_eval_path_dispatch_v1_1(
// CHECK-NEXT: llvm.add %[[ARG]], %[[B]] : i32
// CHECK-NOT: llvm.call
// CHECK: llvm.store
// CHECK-NEXT: llvm.br ^[[CALL]]
// CHECK-NOT: llvm.call

// The constant defined after the second call is live outside its block.
// CHECK-LABEL: llvm.func @used_constant(
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NEXT: %[[STEP:.*]] = llvm.mlir.constant(7 : i32)
// CHECK: llvm.add %{{.*}}, %[[STEP]]

// Both stores use the result of the first call.
// CHECK-LABEL: llvm.func @earlier_value(
// CHECK: %[[FIRST:.*]] = llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NEXT: llvm.store %[[FIRST]]
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NEXT: llvm.store %[[FIRST]]

// The return uses a block argument from the first iteration.
// CHECK-LABEL: llvm.func @live_out(
// CHECK: %[[FIRST:.*]] = llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NEXT: llvm.br ^[[SAVE:bb[0-9]+]](%[[FIRST]] : i32)
// CHECK: ^[[SAVE]](%[[SAVED:[0-9]+]]: i32):
// CHECK: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK: llvm.return %[[SAVED]] : i32

// Each path has its own copy of the address that the first call takes. The
// order of the blocks decides which of two equal calls is compared first.
// CHECK-LABEL: llvm.func @constant_argument(
// CHECK: llvm.br ^[[CALL:bb[0-9]+]]
// CHECK: ^[[CALL]]:
// CHECK-NEXT: %[[STATE:.*]] = llvm.mlir.addressof @__talos_state_value
// CHECK-NEXT: llvm.call @__talos_eval_path_dispatch_v1_{{[0-9]+}}(%[[STATE]])
// CHECK: llvm.br ^[[CALL]]
// CHECK-NOT: llvm.call
// CHECK-LABEL: llvm.func @later_route_first(
// CHECK-COUNT-3: llvm.call @__talos_eval_path_dispatch_v1_
// CHECK-NOT: llvm.call
// CHECK-LABEL: llvm.func @cold(
module attributes {
  schedule.eval.generated, native.closed_executable, runtime.state_bits = 8 : ui64,
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  schedule.eval.checkpoint_routes = [#schedule.checkpoint_route<fourState = @report, actor = 3 : i32, continuation = 9 : i32>, #schedule.checkpoint_route<fourState = @next, actor = 4 : i32, continuation = 9 : i32>],
  schedule.eval.path_probe_routes = [#schedule.path_probe_route<twoState = @report.two_state, probe = @report.probe, checkpointProbe = @report.probe>, #schedule.path_probe_route<twoState = @next.two_state, probe = @report.probe, checkpointProbe = @report.probe>]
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
    %status = llvm.call @talos_rt_v1_scheduler_run_aot_nodes(%ctx, %ctx, %zero) : (!llvm.ptr, !llvm.ptr, i32) -> i32
    llvm.return %status : i32
  }
  llvm.func @__talos_eval_dispatch_v1(%state: !llvm.ptr, %ctx: !llvm.ptr) -> i32 {
    %status = llvm.call @cold(%ctx) : (!llvm.ptr) -> i32
    llvm.return %status : i32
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
  llvm.func @next(%ctx: !llvm.ptr) -> i32 {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @next.two_state(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.selected_two_state, schedule.eval.conditionally_two_state, schedule.eval.four_state_source = @next, schedule.eval.local_promotion_ranges = array<i64>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @repeated(%ctx: !llvm.ptr, %known: i1, %fallback: !llvm.ptr) -> i32 {
    llvm.cond_br %known, ^two, ^four
  ^two:
    %a = llvm.call @report.two_state(%ctx) : (!llvm.ptr) -> i32
    %a1 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a2 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a3 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a4 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a5 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a6 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a7 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a8 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %a9 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^done(%a : i32)
  ^four:
    %true = llvm.mlir.constant(true) : i1
    llvm.store %true, %fallback : i1, !llvm.ptr
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b1 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b2 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b3 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b4 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b5 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b6 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b7 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b8 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %b9 = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^done(%b : i32)
  ^done(%status: i32):
    llvm.return %status : i32
  }
  llvm.func @two_routes(%ctx: !llvm.ptr, %known: i1, %fallback: !llvm.ptr) -> i32 {
    llvm.cond_br %known, ^two, ^four
  ^two:
    %a = llvm.call @report.two_state(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^tailA(%a : i32)
  ^tailA(%argA: i32):
    %newa = llvm.call @next(%ctx) : (!llvm.ptr) -> i32
    %za = llvm.add %argA, %newa : i32
    llvm.br ^done(%za : i32)
  ^four:
    %true = llvm.mlir.constant(true) : i1
    llvm.store %true, %fallback : i1, !llvm.ptr
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^tailB(%b : i32)
  ^tailB(%argB: i32):
    %newb = llvm.call @next(%ctx) : (!llvm.ptr) -> i32
    %zb = llvm.add %argB, %newb : i32
    llvm.br ^done(%zb : i32)
  ^done(%status: i32):
    llvm.return %status : i32
  }
  llvm.func @used_constant(%ctx: !llvm.ptr, %again: !llvm.ptr) -> i32 {
    llvm.br ^second
  ^first:
    %a = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^next(%a : i32)
  ^second:
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %step = llvm.mlir.constant(7 : i32) : i32
    llvm.br ^next(%b : i32)
  ^next(%status: i32):
    %sum = llvm.add %status, %step : i32
    %loop = llvm.load %again : !llvm.ptr -> i1
    llvm.cond_br %loop, ^first, ^done
  ^done:
    llvm.return %sum : i32
  }
  llvm.func @earlier_value(%ctx: !llvm.ptr, %out: !llvm.ptr, %again: !llvm.ptr) {
    llvm.br ^first
  ^first:
    %a = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.store %a, %out : i32, !llvm.ptr
    llvm.br ^next
  ^second:
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.store %a, %out : i32, !llvm.ptr
    llvm.br ^next
  ^next:
    %loop = llvm.load %again : !llvm.ptr -> i1
    llvm.cond_br %loop, ^second, ^done
  ^done:
    llvm.return
  }
  llvm.func @live_out(%ctx: !llvm.ptr, %again: !llvm.ptr) -> i32 {
    llvm.br ^first
  ^first:
    %a = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^save(%a : i32)
  ^save(%saved: i32):
    llvm.br ^next
  ^second:
    %b = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^discard(%b : i32)
  ^discard(%unused: i32):
    llvm.br ^next
  ^next:
    %loop = llvm.load %again : !llvm.ptr -> i1
    llvm.cond_br %loop, ^second, ^done
  ^done:
    llvm.return %saved : i32
  }
  llvm.func @constant_argument(%ctx: !llvm.ptr, %test: i1) -> i32 {
    llvm.cond_br %test, ^two, ^four
  ^two:
    %ca = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %a = llvm.call @report(%ca) : (!llvm.ptr) -> i32
    llvm.return %a : i32
  ^four:
    %cb = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %b = llvm.call @report(%cb) : (!llvm.ptr) -> i32
    llvm.return %b : i32
  }
  llvm.func @later_route_first(%ctx: !llvm.ptr, %pick: i1, %test: i1) -> i32 {
    llvm.cond_br %pick, ^other, ^both
  ^both:
    llvm.cond_br %test, ^left, ^right
  ^other:
    %x = llvm.call @next(%ctx) : (!llvm.ptr) -> i32
    llvm.return %x : i32
  ^left:
    %l = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %la = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %v = llvm.call @next(%la) : (!llvm.ptr) -> i32
    llvm.return %v : i32
  ^right:
    %r = llvm.call @report(%ctx) : (!llvm.ptr) -> i32
    %ra = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    %w = llvm.call @next(%ra) : (!llvm.ptr) -> i32
    llvm.return %w : i32
  }
  llvm.func @cold(%ctx: !llvm.ptr) -> i32 {
    %a = llvm.call @report(%ctx) {no_inline} : (!llvm.ptr) -> i32
    llvm.return %a : i32
  }
}
