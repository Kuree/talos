// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bc && ./bc 2>&1 | FileCheck %s

// The parentheses around an operand and the radix of the constant do not
// change the expression. Changing the grouping or the operator does (32.4.1).
// A skipped COND warns once and leaves the next file effective (32.3, 32.6).
// CHECK-NOT: warning:
// CHECK: other.sdf:{{[0-9]+:[0-9]+}}: warning: SDF condition does not match a specify path from 'a' to 'y'
// CHECK-NOT: warning:
// CHECK: 13 y=1
// CHECK-NEXT: 15 q=1
// CHECK-NEXT: 23 y=0
// CHECK-NEXT: 25 q=0
// CHECK-NOT: warning:

//--- design.sv
`timescale 1ns/1ns
`define ACTIVE(x,y) ((!(x)) && (y))
module dut(input wire a, g, h, input wire [1:0] sel,
           output wire y, output logic q=0);
  assign y=a;
  always @(a) q=a;
  specify
    if (g || (h && (sel[1] == 1'b1))) (a => y) = 7;
    if (g || (h && (sel[1] != 1'b1))) (a => y) = 8;
    if (`ACTIVE(g,h)) (a => q) = 9;
  endspecify
endmodule
module top;
  bit a;
  wire y,q;
  dut u(a,1'b0,1'b1,2'b10,y,q);
  initial begin
    #2 $sdf_annotate("other.sdf",u);
    #3 $sdf_annotate("add.sdf",u);
    #5 a=1;
    #10 a=0;
  end
  always @(y) if ($time>=10) $display("%0d y=%b",$time,y);
  always @(q) if ($time>=10) $display("%0d q=%b",$time,q);
endmodule

//--- other.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (COND (g || h && sel[1] == 1) (IOPATH a y (2)))
      (COND ((g || h) && sel[1] == 1'b1) (IOPATH a y (8)))
      (COND (g || h && sel[1] != 1) (IOPATH a y (6)))
      (COND (!g && (h)) (IOPATH a q (5)))))))

//--- add.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (INCREMENT
      (COND (g || ((h) && (sel[1] == 1'B1))) (IOPATH a y (1)))))))
