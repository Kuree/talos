// RUN: talos-opt %s --materialize-native-eval-transactions -o %t.mlir
// RUN: FileCheck %s < %t.mlir

// The coordinator polls between two owners for a failure of the ordered NBA
// queue and for a priority wake (1800-2023 4.5, 16.12). An owner whose whole
// call tree is generated code over generated memory can cause neither, so the
// poll after it repeats the clear answer before it. Any other owner keeps it.
!queue = !llvm.struct<(ptr, i32, i32, i32)>
module {
  llvm.mlir.global internal @__talos_eval_ordered_nba_queue_v1() : !queue {
    %zero = llvm.mlir.zero : !queue
    llvm.return %zero : !queue
  }
  llvm.mlir.global internal @state(0 : i64) : i64
  llvm.func @talos_rt_v1_scheduler_priority_signal_pending(!llvm.ptr) -> i32
  llvm.func @talos_rt_v1_scheduler_fail(!llvm.ptr, i32)
  llvm.func @talos_rt_v1_scheduler_time(!llvm.ptr) -> i64
  llvm.func @import()

  llvm.func @store_state(%ctx: !llvm.ptr) {
    %state = llvm.mlir.addressof @state : !llvm.ptr
    %old = llvm.load %state : !llvm.ptr -> i64
    %new = llvm.add %old, %old : i64
    llvm.store %new, %state : i64, !llvm.ptr
    llvm.return
  }
  llvm.func @capture(%ctx: !llvm.ptr) {
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %one = llvm.mlir.constant(1 : i32) : i32
    %size = llvm.getelementptr %queue[0, 1] : (!llvm.ptr) -> !llvm.ptr, !queue
    llvm.store %one, %size : i32, !llvm.ptr
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.return
  }
  // The runtime answers with the time and does nothing else. Every caller
  // passes generated memory for %slot.
  llvm.func @fill_slot(%ctx: !llvm.ptr, %slot: !llvm.ptr) {
    %zero = llvm.mlir.constant(0 : i8) : i8
    %size = llvm.mlir.constant(8 : i64) : i64
    "llvm.intr.memset"(%slot, %zero, %size) <{isVolatile = false}> : (!llvm.ptr, i8, i64) -> ()
    %time = llvm.call @talos_rt_v1_scheduler_time(%ctx) : (!llvm.ptr) -> i64
    llvm.store %time, %slot : i64, !llvm.ptr
    llvm.return
  }
  // A failure on one path only, two calls down.
  llvm.func @fail(%ctx: !llvm.ptr) {
    %one = llvm.mlir.constant(1 : i32) : i32
    llvm.call @talos_rt_v1_scheduler_fail(%ctx, %one) : (!llvm.ptr, i32) -> ()
    llvm.return
  }
  llvm.func @may_fail(%ctx: !llvm.ptr) {
    %state = llvm.mlir.addressof @state : !llvm.ptr
    %bad = llvm.load %state : !llvm.ptr -> i1
    llvm.cond_br %bad, ^fail, ^done
  ^fail:
    llvm.call @fail(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^done
  ^done:
    llvm.return
  }
  llvm.func @call_import(%ctx: !llvm.ptr) {
    llvm.call @import() : () -> ()
    llvm.return
  }
  llvm.func @call_pointer(%ctx: !llvm.ptr) {
    %state = llvm.mlir.addressof @state : !llvm.ptr
    %target = llvm.load %state : !llvm.ptr -> !llvm.ptr
    llvm.call %target(%ctx) : !llvm.ptr, (!llvm.ptr) -> ()
    llvm.return
  }
  llvm.func @store_context(%ctx: !llvm.ptr) {
    %one = llvm.mlir.constant(1 : i8) : i8
    llvm.store %one, %ctx : i8, !llvm.ptr
    llvm.return
  }
  llvm.func @recurse(%ctx: !llvm.ptr) {
    llvm.call @recurse(%ctx) : (!llvm.ptr) -> ()
    llvm.return
  }
  // Generated code latches a failed growth of the queue.
  llvm.func @fail_queue(%ctx: !llvm.ptr) {
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %one = llvm.mlir.constant(1 : i32) : i32
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    llvm.store %one, %error : i32, !llvm.ptr
    llvm.return
  }

  // CHECK-LABEL: llvm.func @after_store(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @store_state(
  // CHECK-NOT: llvm.load
  // CHECK-NOT: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_store(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_capture(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @capture(
  // CHECK-NOT: llvm.load
  // CHECK-NOT: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_capture(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @capture(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_fill(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @fill_slot(
  // CHECK-NOT: llvm.load
  // CHECK-NOT: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_fill(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    %state = llvm.mlir.addressof @state : !llvm.ptr
    llvm.call @fill_slot(%ctx, %state) : (!llvm.ptr, !llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_may_fail(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @may_fail(
  // CHECK: llvm.load
  // CHECK: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_may_fail(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @may_fail(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_import(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @call_import(
  // CHECK: llvm.load
  // CHECK: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_import(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @call_import(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_pointer(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @call_pointer(
  // CHECK: llvm.load
  // CHECK: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_pointer(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @call_pointer(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_context_store(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @store_context(
  // CHECK: llvm.load
  // CHECK: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_context_store(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @store_context(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_recursion(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @recurse(
  // CHECK: llvm.load
  // CHECK: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_recursion(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @recurse(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
  // CHECK-LABEL: llvm.func @after_queue_failure(
  // CHECK: priority_signal_pending
  // CHECK: llvm.call @fail_queue(
  // CHECK: llvm.load
  // CHECK-NOT: priority_signal_pending
  // CHECK: llvm.return
  llvm.func @after_queue_failure(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %queue = llvm.mlir.addressof @__talos_eval_ordered_nba_queue_v1 : !llvm.ptr
    %error = llvm.getelementptr %queue[0, 3] : (!llvm.ptr) -> !llvm.ptr, !queue
    %q0 = llvm.load %error : !llvm.ptr -> i32
    %ok0 = arith.cmpi eq, %q0, %zero : i32
    cf.cond_br %ok0, ^signal0, ^leave(%q0 : i32)
  ^signal0:
    %p0 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake0 = arith.cmpi ne, %p0, %zero : i32
    cf.cond_br %wake0, ^leave(%p0 : i32), ^owner
  ^owner:
    llvm.call @fail_queue(%ctx) : (!llvm.ptr) -> ()
    %q1 = llvm.load %error : !llvm.ptr -> i32
    %ok1 = arith.cmpi eq, %q1, %zero : i32
    cf.cond_br %ok1, ^signal1, ^leave(%q1 : i32)
  ^signal1:
    %p1 = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake1 = arith.cmpi ne, %p1, %zero : i32
    cf.cond_br %wake1, ^leave(%p1 : i32), ^next
  ^next:
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    llvm.br ^leave(%zero : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }

  // A word executor starts with what its callers leave pending: nothing after
  // a clear poll, everything after an unproved owner or for an outside caller.
  // CHECK-LABEL: llvm.func @clean_word(
  // CHECK-NOT: priority_signal_pending
  // CHECK-LABEL: llvm.func @pending_word(
  // CHECK: priority_signal_pending
  // CHECK-LABEL: llvm.func @exported_word(
  // CHECK: priority_signal_pending
  // CHECK-LABEL: llvm.func @coordinator(
  llvm.func @clean_word(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  llvm.func @pending_word(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  llvm.func @exported_word(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    llvm.call @store_state(%ctx) : (!llvm.ptr) -> ()
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    llvm.return %p : i32
  }
  llvm.func @coordinator(%ctx: !llvm.ptr) -> i32 attributes {schedule.eval.role = #schedule.eval_role<dispatch>} {
    %zero = llvm.mlir.constant(0 : i32) : i32
    %p = llvm.call @talos_rt_v1_scheduler_priority_signal_pending(%ctx) : (!llvm.ptr) -> i32
    %wake = arith.cmpi ne, %p, %zero : i32
    cf.cond_br %wake, ^leave(%p : i32), ^words
  ^words:
    %a = llvm.call @clean_word(%ctx) : (!llvm.ptr) -> i32
    llvm.call @may_fail(%ctx) : (!llvm.ptr) -> ()
    %b = llvm.call @pending_word(%ctx) : (!llvm.ptr) -> i32
    llvm.br ^leave(%b : i32)
  ^leave(%status: i32):
    llvm.return %status : i32
  }
}
