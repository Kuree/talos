// RUN: talos-opt %s --materialize-native-eval-transactions -o %t.mlir
// RUN: FileCheck %s < %t.mlir

// A disarmed waiter costs no slow query. The next owner publishes a priority
// wake, then the following one disarms it. Each poll observes the state at
// its own boundary (1800-2023 4.5, 16.12).
// CHECK-LABEL: llvm.func @__talos_eval_dispatch_v1(
// CHECK: %[[FLAG:.*]] = llvm.call @talos_rt_v1_scheduler_priority_signal_flag(
// CHECK: llvm.load %[[FLAG]]
// CHECK: llvm.cond_br
// CHECK: llvm.call @talos_rt_v1_scheduler_priority_signal_pending(
// CHECK: llvm.load %[[FLAG]]
// CHECK: llvm.load %[[FLAG]]
module attributes {schedule.eval.runtime_calendar, schedule.eval.assertion_observers = true} {
  llvm.func @talos_rt_v1_scheduler_priority_signal_flag(!llvm.ptr) -> !llvm.ptr
  llvm.func @talos_rt_v1_scheduler_priority_signal_pending(!llvm.ptr) -> i32
  llvm.func @__talos_eval_dispatch_v1(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %a = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %one = llvm.mlir.constant(1 : i8) : i8
    llvm.store %one, %ctx : i8, !llvm.ptr
    %b = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %zero = llvm.mlir.constant(0 : i8) : i8
    llvm.store %zero, %ctx : i8, !llvm.ptr
    %c = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %sum = llvm.add %a, %b : i32
    %total = llvm.add %sum, %c : i32
    llvm.return %total : i32
  }
  // A single poll that the owner loop reaches on every turn reads the latch
  // inline too; a single poll outside any loop stays one runtime call.
  // CHECK-LABEL: llvm.func @owner_loop(
  // CHECK: %[[LOOP_FLAG:.*]] = llvm.call @talos_rt_v1_scheduler_priority_signal_flag(
  // CHECK: llvm.load %[[LOOP_FLAG]]
  // CHECK: llvm.cond_br
  // CHECK: llvm.call @talos_rt_v1_scheduler_priority_signal_pending(
  // CHECK-LABEL: llvm.func @once(
  // CHECK-NOT: priority_signal_flag
  // CHECK: llvm.call @talos_rt_v1_scheduler_priority_signal_pending(
  // CHECK-NEXT: llvm.return
  llvm.func @owner_loop(%ctx: !llvm.ptr, %n: i32) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    llvm.br ^loop(%n : i32)
  ^loop(%i: i32):
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %zero = llvm.mlir.constant(0 : i32) : i32
    %one = llvm.mlir.constant(1 : i32) : i32
    %done = llvm.icmp "eq" %i, %zero : i32
    %next = llvm.sub %i, %one : i32
    llvm.cond_br %done, ^exit, ^loop(%next : i32)
  ^exit:
    llvm.return %p : i32
  }
  llvm.func @once(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  // The coordinator hands the latch's address to a word executor that only it
  // calls. An executor whose address escapes keeps its signature.
  // CHECK-LABEL: llvm.func @word(
  // CHECK-SAME: %[[CTX:[^:]*]]: !llvm.ptr, %[[GIVEN:[^:]*]]: !llvm.ptr)
  // CHECK-NOT: priority_signal_flag
  // CHECK: llvm.load %[[GIVEN]]
  // CHECK: llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%[[CTX]])
  llvm.func @word(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  // CHECK-LABEL: llvm.func @escaping(
  // CHECK-SAME: %{{[^:,]*}}: !llvm.ptr)
  llvm.func @escaping(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  // CHECK-LABEL: llvm.func @coordinator(
  // CHECK: %[[OWN:.*]] = llvm.call @talos_rt_v1_scheduler_priority_signal_flag(
  // CHECK: llvm.call @word(%{{.*}}, %[[OWN]])
  // CHECK: llvm.call @escaping(%{{[^,]*}}) :
  llvm.func @coordinator(%ctx: !llvm.ptr) -> !llvm.ptr attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %a = llvm.call @word(%ctx) : (!llvm.ptr) -> i32
    %b = llvm.call @escaping(%ctx) : (!llvm.ptr) -> i32
    %address = llvm.mlir.addressof @escaping : !llvm.ptr
    llvm.return %address : !llvm.ptr
  }
}
