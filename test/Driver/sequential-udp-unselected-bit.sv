// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.bits && %t.bits | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 29.3.4, 29.5: only a change of an input gives a sequential UDP
// its next state. v[2] is no input while i is 0. The first run uses the inputs
// that the simulation starts with.

primitive toggle(output reg q = 1'b0, input a, b);
  table
    0 ? : ? : 0;
    1 ? : 0 : 1;
    1 ? : 1 : 0;
  endtable
endprimitive

primitive start(output reg q = 1'b0, input a);
  table
    0 : 0 : 1;
    0 : 1 : 0;
    1 : ? : -;
  endtable
endprimitive

module top;
  bit [3:0] v;
  bit [1:0] i;
  wire now, later, first;
  toggle u(now, v[i], v[1]);
  toggle #2 d(later, v[i], v[1]);
  start s(first, 1'b0);
  initial begin
    #1 $monitor("%0t: %b %b %b", $time, now, later, first);
    #9 v[0] = 1;
    #10 v[2] = 1;
    #10 v[1] = 1;
    #10 i = 2;
    #10 v[3] = 1;
    #10 i = 3;
    #10 $finish(0);
  end
endmodule

// v[2] and v[3] are 1 too, so no change of i changes an input.
// CHECK: 1: 0 0 1
// CHECK-NEXT: 10: 1 0 1
// CHECK-NEXT: 12: 1 1 1
// CHECK-NEXT: 30: 0 1 1
// CHECK-NEXT: 32: 0 0 1
// CHECK-NOT: :
