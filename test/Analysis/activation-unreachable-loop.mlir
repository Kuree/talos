// RUN: talos-opt %s --test-talos-activation-canonicalize -o /dev/null 2>&1 | FileCheck %s
// RUN: talos-opt %s --test-talos-activation-control-flow -o /dev/null 2>&1 | FileCheck %s --check-prefix=THREAD

// The bottom-up greedy traversal visits the test before the backedge.
// The incoming value depends on the header argument through two operations.
// CHECK-LABEL: canonicalize @activation converged=1
// CHECK-NEXT: func.func @activation(
// CHECK-NEXT: return %arg0 : i32
// THREAD-LABEL: control @activation changed=1
// THREAD-NEXT: func.func @activation(
// THREAD-NEXT: return %arg0 : i32
func.func @activation(%x: i32, %choose: i1) -> i32 {
  %one = arith.constant 1 : i32
  %true = arith.constant true
  %false = arith.constant false
  cf.cond_br %choose, ^dispatch(%true : i1), ^dispatch(%false : i1)
^dispatch(%flag: i1):
  cf.cond_br %flag, ^test, ^exit
^loop(%i: i32):
  %again = arith.cmpi slt, %i, %x : i32
  cf.cond_br %again, ^body, ^exit
^body:
  %tmp = arith.addi %i, %one : i32
  %next = arith.addi %tmp, %one : i32
  cf.br ^loop(%next : i32)
^test:
  %never = arith.cmpi ne, %x, %x : i32
  cf.cond_br %never, ^loop(%x : i32), ^exit
^exit:
  return %x : i32
}
