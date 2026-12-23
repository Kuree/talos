// The name of a ref port is that of its ref obj. A put to a ref obj writes the
// object that it refers to, and a cbValueChange on it follows that object. A
// put to a select of an array element or structure member writes the element
// that the index selects at that time (IEEE 1800-2023 7.4.5, 37.15, 37.17,
// 38.34, 38.36.1).

// RUN: %target_clang %target_pic -c %S/Inputs/ref-port-write.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

module inner(ref int a);
  always @(a) $display("%0t %m %0d", $time, a);
endmodule

module outer(ref int p);
  inner nested(p);
endmodule

module top;
  int grid[2][2], list[4], whole, index = 2;
  struct { int field; } record;
  outer element(grid[1][0]);
  outer member(record.field);
  outer variable(whole);
  import "DPI-C" context function void put_ports();
  import "DPI-C" context function void put_select();
  bit never;
  always @(posedge never) begin : statements
    list[index] = 1;
  end
  initial begin
    #1 put_ports();
    #5 $display("%0d %0d %0d", grid[1][0], record.field, whole);
    grid[1][0] = 7;
    #1 put_select();
    index = 9;
    put_select();
    $display("%p", list);
    $finish(0);
  end
endmodule

// CHECK: top.element.p vpiRefObj
// CHECK-NEXT: top.member.nested.a vpiRefObj
// CHECK-NEXT: top.variable.nested.a vpiRefObj
// CHECK-NEXT: change top.element.p 10
// CHECK-NEXT: 1 top.element.nested 10
// CHECK-NEXT: change top.member.nested.a 11
// CHECK-NEXT: 2 top.member.nested 11
// CHECK-NEXT: change top.variable.nested.a 12
// CHECK-NEXT: 3 top.variable.nested 12
// CHECK-NEXT: 10 11 12
// CHECK-NEXT: change top.element.p 7
// CHECK-NEXT: 6 top.element.nested 7
// CHECK-NEXT: put list[index]: ok
// CHECK-NEXT: put list[index]: VPI select has no writable span
// CHECK-NEXT: '{0, 0, 42, 0}
