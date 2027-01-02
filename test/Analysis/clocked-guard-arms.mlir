// RUN: talos-opt %s --test-talos-clocked-guard-arms -o /dev/null 2>&1 | FileCheck %s

// CHECK: @one_sided_guards entry_bypasses=true guards=3
// CHECK-NEXT: guard tag=g0 one_sided=true true_bypasses=true
// CHECK-NEXT: guard tag=g1 one_sided=true true_bypasses=true
// CHECK-NEXT: guard tag=g2 one_sided=true true_bypasses=true

module {
  llvm.func @one_sided_guards(%cond: i1, %p: !llvm.ptr) {
    %c1 = llvm.mlir.constant(1 : i32) : i32
    llvm.cond_br %cond, ^j1, ^a1 {test.tag = "g0"}
  ^a1:
    llvm.store %c1, %p : i32, !llvm.ptr
    llvm.br ^j1
  ^j1:
    llvm.cond_br %cond, ^j2, ^a2 {test.tag = "g1"}
  ^a2:
    llvm.store %c1, %p : i32, !llvm.ptr
    llvm.br ^j2
  ^j2:
    llvm.cond_br %cond, ^j3, ^a3 {test.tag = "g2"}
  ^a3:
    llvm.store %c1, %p : i32, !llvm.ptr
    llvm.br ^j3
  ^j3:
    llvm.cond_br %cond, ^j4, ^a4 {test.tag = "g3"}
  ^a4:
    llvm.store %c1, %p : i32, !llvm.ptr
    llvm.br ^j4
  ^j4:
    llvm.return
  }
}
