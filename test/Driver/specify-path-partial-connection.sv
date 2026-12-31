// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Resolve the child and local drivers before applying the path (6.6,
// 28.12, 30.5.3). Only the upper bit can rise when both drive.
module inv(input wire a, output wire y);
  assign y = ~a;
endmodule
module part(input wire a, output wire [1:0] y);
  inv child(a, y[0]);
  assign y = {2{a}};
  specify (a *> y) = 3; endspecify
endmodule
module top;
  bit a;
  wire [1:0] y;
  part dut(a,y);
  initial #20 a=1;
  always @(y) if ($time) $display("%0d %b",$time,y);
endmodule
// CHECK: 3 0x
// CHECK-NEXT: 23 1x
