// RUN: not talos --std=1800-2023 -O0 %s -o %t 2>&1 | FileCheck %s

// A selected row or member with an associative array, a dynamic container or a
// class handle has no sampled value either. It is refused instead of read as it
// is now (IEEE 1800-2023 16.5.1).
module top;
  class C;
  endclass
  typedef struct { int x; int m[int]; } M;
  typedef struct { int x; int q[$]; } Q;
  typedef struct { M inner; } N;
  typedef struct { int x; C h; } H;
  bit c;
  int i, n;
  M rows[4];
  Q queues[4];
  N outer;
  H holder;
  C handles[4];
  function automatic int first(M value);
    return value.x;
  endfunction
  // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: can't sample a value with members of dynamic size or class type
  assert property (@(posedge c) rows[1] == rows[i]);
  // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: can't sample a value with members of dynamic size or class type
  assert property (@(posedge c) outer.inner == rows[2]);
  // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: can't sample a value with members of dynamic size or class type
  always @(posedge c) n = $sampled(first(rows[1]));
  // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: can't sample a value of class type
  assert property (@(posedge c) handles[i] == null);
  // CHECK-DAG: [[#@LINE+1]]:{{[0-9]+}}): error: can't sample a value of class type
  assert property (@(posedge c) holder.h == null);
  // A member of a fixed size beside them has one.
  assert property (@(posedge c) queues[i].x == 0);
endmodule
