// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-unrelated-switch-path.c -I%resource_dir/include -o %t.so
// RUN: talos --vpi=full -O0 %s %t.so -o %t.o0
// RUN: %t.o0 | FileCheck %s --match-full-lines
// RUN: talos --vpi=full -O3 %s %t.so -o %t.o3
// RUN: %t.o3 | FileCheck %s --match-full-lines
// RUN: talos --vpi=full -O3 --execution-tier=bytecode %s %t.so -o %t.bc
// RUN: %t.bc | FileCheck %s --match-full-lines

// A VPI deposit on an unrelated net must not update or cancel pending path
// events in a switch network (IEEE 1800-2023 28.8, 30.5.3, 38.34).
// CHECK: mon 0 z 00
// CHECK-NEXT: mon 8 0 00
// CHECK-NEXT: mon 12 0 01
// CHECK-NEXT: change 28 1
// CHECK-NEXT: mon 28 1 01
// CHECK-NEXT: change 48 0
// CHECK-NEXT: mon 48 0 01
// CHECK-NEXT: change 68 1
// CHECK-NEXT: mon 68 1 01
// CHECK-NEXT: mon 80 1 11

`timescale 1ns/1ns
module leaf(input wire a, k, output wire y);
  wire w = a;
  wire q = k;
  tran (y, w);
  tranif1 (y, q, 1'b0);
  specify (a => y) = 8; endspecify
endmodule

module top;
  bit a, k, b;
  wire y;
  leaf u(a, k, y);
  wire [1:0] other;
  assign other = {b, b};
  initial begin
    #20 a = 1;
    #2 k = 1;
    #18 a = 0;
    #2 k = 0;
    #18 a = 1;
    #20 b = 1;
    #10 $finish(0);
  end
  initial $monitor("mon %0d %b %b", $time, y, other);
  always @(y) if ($time > 10) $display("change %0d %b", $time, y);
endmodule
