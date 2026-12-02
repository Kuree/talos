// RUN: talos-opt %s --pass-pipeline='builtin.module(llvm.func(weight-native-clocked-guards))' | FileCheck %s

// A one-sided guard of a clocked kernel predicts the bypass of its arm, on
// either successor; weights already present stay.
// CHECK-LABEL: llvm.func @arms(
// CHECK: llvm.cond_br %arg0 weights([1, 16]), ^bb1, ^bb2
// CHECK: llvm.cond_br %arg1 weights([16, 1]), ^bb4, ^bb3
// CHECK: llvm.cond_br %arg2 weights([7, 9]), ^bb5, ^bb6
llvm.func @arms(%c: i1, %d: i1, %e: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %c, ^arm1, ^join1
^arm1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^join1
^join1:
  llvm.cond_br %d, ^join2, ^arm2
^arm2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^join2
^join2:
  llvm.cond_br %e weights([7, 9]), ^arm3, ^join3
^arm3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^join3
^join3:
  llvm.return
}

// Only clocked kernels are weighted.
// CHECK-LABEL: llvm.func @eval_body(
// CHECK-NOT: weights
// CHECK: llvm.return
llvm.func @eval_body(%c: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<eval_body>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %c, ^arm, ^join
^arm:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^join
^join:
  llvm.return
}

// An early return, a branch whose join only returns, a loop exit test and a
// loop's back edge guard no arm.
// CHECK-LABEL: llvm.func @not_guards(
// CHECK-NOT: weights
// CHECK: llvm.return
llvm.func @not_guards(%c: i1, %d: i1, %n: i64, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %one = llvm.mlir.constant(1 : i64) : i64
  llvm.cond_br %c, ^exit, ^rest
^exit:
  llvm.return
^rest:
  llvm.br ^header(%zero : i64)
^header(%i: i64):
  %done = llvm.icmp "uge" %i, %n : i64
  llvm.cond_br %done, ^after, ^body
^body:
  llvm.store %v, %p : i32, !llvm.ptr
  %next = llvm.add %i, %one : i64
  %again = llvm.icmp "ult" %next, %n : i64
  llvm.cond_br %again, ^header(%next : i64), ^after
^after:
  llvm.cond_br %d, ^last, ^done
^last:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^done
^done:
  llvm.return
}

// A two-sided update testing the entry condition runs the way at least three
// one-sided guards of that condition bypass; one testing anything else is
// left alone. (Each join here leads on: a join that only returns guards no
// arm.)
// CHECK-LABEL: llvm.func @entry_condition(
// CHECK-COUNT-3: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0 weights([16, 1]), ^bb7, ^bb8
// CHECK: llvm.cond_br %arg1, ^bb10, ^bb11
llvm.func @entry_condition(%s: i1, %q: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %s, ^j1, ^a1
^a1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^a2
^a2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s, ^j3, ^a3
^a3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^j3:
  llvm.cond_br %s, ^t1, ^f1
^t1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j4
^f1:
  llvm.br ^j4
^j4:
  llvm.cond_br %q, ^t2, ^f2
^t2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j5
^f2:
  llvm.br ^j5
^j5:
  llvm.br ^end
^end:
  llvm.return
}

// Two agreeing one-sided guards are too few to predict a two-sided update.
// CHECK-LABEL: llvm.func @entry_condition_unclear(
// CHECK-COUNT-2: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0, ^bb5, ^bb6
llvm.func @entry_condition_unclear(%s: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %s, ^j1, ^a1
^a1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^a2
^a2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s, ^t, ^f
^t:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^f:
  llvm.br ^j3
^j3:
  llvm.br ^end
^end:
  llvm.return
}

// A single block guards nothing, and a function without the role is left
// alone.
// CHECK-LABEL: llvm.func @single_block(
// CHECK-LABEL: llvm.func @no_role(
// CHECK: llvm.cond_br %arg0, ^bb1, ^bb2
llvm.func @single_block(%p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.return
}
llvm.func @no_role(%c: i1, %p: !llvm.ptr) attributes {passthrough = ["noinline"]} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %c, ^arm, ^join
^arm:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^join
^join:
  llvm.return
}

// In a loop, a guard whose join stays in the loop is weighted. A back edge
// is not, even when its join is in the loop (the loop's only exit follows the
// second latch), and neither is a two-sided update of the entry condition. Guards of the entry condition in a loop do
// not vote: with only the entry guard voting, the diamond after the loop is
// left alone.
// CHECK-LABEL: llvm.func @loops(
// CHECK: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg1 weights([1, 16])
// CHECK: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0, ^
// CHECK: llvm.cond_br %arg2, ^
// CHECK: llvm.cond_br %arg3, ^
// CHECK: llvm.cond_br %arg0, ^
llvm.func @loops(%s: i1, %c: i1, %x: i1, %y: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %one = llvm.mlir.constant(1 : i64) : i64
  llvm.cond_br %s, ^pre, ^arm0
^arm0:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^pre
^pre:
  llvm.br ^header(%zero : i64)
^header(%i: i64):
  llvm.cond_br %c, ^arm1, ^j1
^arm1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^arm2
^arm2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s, ^j3, ^arm3
^arm3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^j3:
  llvm.cond_br %s, ^t, ^f
^t:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^latch
^f:
  llvm.br ^latch
^latch:
  %next = llvm.add %i, %one : i64
  llvm.cond_br %x, ^header(%next : i64), ^more
^more:
  llvm.cond_br %y, ^header(%next : i64), ^after
^after:
  llvm.cond_br %s, ^t2, ^f2
^t2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^done
^f2:
  llvm.br ^done
^done:
  llvm.br ^end
^end:
  llvm.return
}

// The majority needs three times as many agreeing guards as dissenting ones:
// three against one predicts the two-sided update, three against two does
// not. A guard that already carries weights does not vote.
// CHECK-LABEL: llvm.func @majority(
// CHECK-COUNT-3: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0 weights([1, 16])
// CHECK: llvm.cond_br %arg0 weights([16, 1]), ^
// CHECK-LABEL: llvm.func @no_majority(
// CHECK-COUNT-3: llvm.cond_br %arg0 weights([16, 1])
// CHECK-COUNT-2: llvm.cond_br %arg0 weights([1, 16])
// CHECK: llvm.cond_br %arg0, ^
// CHECK-LABEL: llvm.func @weighted_votes(
// CHECK-COUNT-2: llvm.cond_br %arg0 weights([16, 1])
// CHECK: llvm.cond_br %arg0 weights([5, 6])
// CHECK: llvm.cond_br %arg0, ^
llvm.func @majority(%s: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %s, ^j1, ^a1
^a1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^a2
^a2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s, ^j3, ^a3
^a3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^j3:
  llvm.cond_br %s, ^a4, ^j4
^a4:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j4
^j4:
  llvm.cond_br %s, ^t, ^f
^t:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j5
^f:
  llvm.br ^j5
^j5:
  llvm.br ^end
^end:
  llvm.return
}
llvm.func @no_majority(%s: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %s, ^j1, ^a1
^a1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^a2
^a2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s, ^j3, ^a3
^a3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^j3:
  llvm.cond_br %s, ^a4, ^j4
^a4:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j4
^j4:
  llvm.cond_br %s, ^a5, ^j5
^a5:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j5
^j5:
  llvm.cond_br %s, ^t, ^f
^t:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j6
^f:
  llvm.br ^j6
^j6:
  llvm.br ^end
^end:
  llvm.return
}
llvm.func @weighted_votes(%s: i1, %p: !llvm.ptr) attributes {schedule.eval.role = #schedule.eval_role<clocked_kernel>} {
  %v = llvm.mlir.constant(1 : i32) : i32
  llvm.cond_br %s, ^j1, ^a1
^a1:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j1
^j1:
  llvm.cond_br %s, ^j2, ^a2
^a2:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j2
^j2:
  llvm.cond_br %s weights([5, 6]), ^j3, ^a3
^a3:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j3
^j3:
  llvm.cond_br %s, ^t, ^f
^t:
  llvm.store %v, %p : i32, !llvm.ptr
  llvm.br ^j4
^f:
  llvm.br ^j4
^j4:
  llvm.br ^end
^end:
  llvm.return
}
