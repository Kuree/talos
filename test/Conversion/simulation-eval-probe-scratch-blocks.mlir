// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The body of a known-path predicate has two blocks that are the same but for
// their scratch buffer. They stay two: a merged one would take the buffer as an
// argument, and LLVM accepts a lifetime marker only on an allocation.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @scratch_blocks {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.predicate"
    simulation.func @predicate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %which: i1 {simulation.capture_kind = 2 : i32},
        %byte: i8 {simulation.capture_kind = 2 : i32}) -> i8
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}>
        attributes {schedule.eval.path_known_predicate} {
      %one = llvm.mlir.constant(1 : i64) : i64
      %first = llvm.alloca %one x i8 {alignment = 1 : i64} : (i64) -> !llvm.ptr
      %second = llvm.alloca %one x i8 {alignment = 1 : i64} : (i64) -> !llvm.ptr
      cf.cond_br %which, ^left, ^right
    ^left:
      llvm.intr.lifetime.start %first : !llvm.ptr
      llvm.store %byte, %first : i8, !llvm.ptr
      %a = llvm.load volatile %first : !llvm.ptr -> i8
      llvm.intr.lifetime.end %first : !llvm.ptr
      cf.br ^join(%a : i8)
    ^right:
      llvm.intr.lifetime.start %second : !llvm.ptr
      llvm.store %byte, %second : i8, !llvm.ptr
      %b = llvm.load volatile %second : !llvm.ptr -> i8
      llvm.intr.lifetime.end %second : !llvm.ptr
      cf.br ^join(%b : i8)
    ^join(%value: i8):
      simulation.return %value : i8
    }
  }
}

// The two buffers, which are never live together, then share one slot.
// CHECK-LABEL: llvm.func @predicate(
// CHECK: %[[SLOT:.*]] = llvm.alloca
// CHECK: llvm.cond_br %{{[a-z0-9]+}}, ^bb1, ^bb2
// CHECK: llvm.intr.lifetime.start %[[SLOT]] : !llvm.ptr
// CHECK: llvm.intr.lifetime.end %[[SLOT]] : !llvm.ptr
// CHECK: ^bb2:
// CHECK: llvm.intr.lifetime.start %[[SLOT]] : !llvm.ptr
// CHECK: llvm.intr.lifetime.end %[[SLOT]] : !llvm.ptr
