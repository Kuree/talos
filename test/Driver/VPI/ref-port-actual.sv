// vpiActual of a ref port is the object that it refers to, also when that is an
// element of an array or a member of a structure, and through a chain of ref
// ports (IEEE 1800-2023 37.15 details 1 and 3, 37.17 detail 7).

// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-actual.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

module inner(ref int a, ref logic [3:0] b);
endmodule

module outer(ref int p, ref logic [3:0] q);
  inner nested(p, q);
endmodule

module top;
  int grid[2][2];
  int whole;
  logic [3:0] list[2], vector;
  struct { int field; logic [3:0] bits; } record;
  outer element(grid[1][0], list[1]);
  outer member(record.field, record.bits);
  outer variable(whole, vector);
  import "DPI-C" context function void walk();
  initial begin
    grid[1][0] = 10;
    list[1] = 5;
    record.field = 20;
    record.bits = 6;
    whole = 30;
    vector = 7;
    #1 walk();
    $finish(0);
  end
endmodule

// CHECK: top.element.p: vpiVarSelect top.grid[1][0] 10
// CHECK-NEXT: top.element.q: vpiVarSelect top.list[1] 5
// CHECK-NEXT: top.element.nested.a: vpiVarSelect top.grid[1][0] 10
// CHECK-NEXT: top.element.nested.b: vpiVarSelect top.list[1] 5
// CHECK-NEXT: top.member.p: vpiIntVar top.record.field 20
// CHECK-NEXT: top.member.q: vpiReg top.record.bits 6
// CHECK-NEXT: top.member.nested.a: vpiIntVar top.record.field 20
// CHECK-NEXT: top.member.nested.b: vpiReg top.record.bits 6
// CHECK-NEXT: top.variable.p: vpiIntVar top.whole 30
// CHECK-NEXT: top.variable.q: vpiReg top.vector 7
// CHECK-NEXT: top.variable.nested.a: vpiIntVar top.whole 30
// CHECK-NEXT: top.variable.nested.b: vpiReg top.vector 7
