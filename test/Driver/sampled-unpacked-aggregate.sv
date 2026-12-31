// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1: whole unpacked arrays and structs in assertions and
// $sampled read Preponed values. Before the three edges, the strings are
// both empty, both "a", and then "b" and "a".
module top;
  bit c;
  typedef struct { int x; logic [2:0] v; real r; } S;
  typedef struct { string s; int count; } StrS;
  S a[2];
  int p[3], q[3];
  StrS sa[2];

  initial begin
    #1 a[1].x = 1; a[1].v = 3'b1xz; a[1].r = 1.5; p[2] = 1;
       sa[0].s = "a"; sa[1].s = "a"; c <= 1;
    #1 a[0] = a[1]; q = p;
    #1 a[1].x = 2; a[1].r = 3.0; p[2] = 2;
       sa[0].s = "b"; c <= 0;
    #1 a[0] = a[1]; q = p;
    #1 a[1].x = 3; a[1].r = 4.5; p[2] = 3;
       sa[1].s = "b"; c <= 1;
    #1 $finish(0);
  end

  assert property (@(c) a[0] === a[1])
    $display("struct P"); else $display("struct F");
  assert property (@(c) sa[0] == sa[1])
    $display("str P"); else $display("str F");
  always @(c) $display("arr %b", $sampled(p == q));
endmodule

// CHECK-DAG: arr 1
// CHECK-DAG: struct P
// CHECK-DAG: str P
// CHECK: arr 1
// CHECK-DAG: struct P
// CHECK-DAG: str P
// CHECK: arr 1
// CHECK-DAG: struct P
// CHECK-DAG: str F
