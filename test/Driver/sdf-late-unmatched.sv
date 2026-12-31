// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o sim && ./sim 2>&1 | FileCheck %s

// A skipped record identifies its keyword and cell. Continue with
// later annotations in the same file (32.3, 32.5).
// CHECK-NOT: warning:
// CHECK: delays.sdf:{{[0-9:]+}}: warning: cannot apply SDF IOPATH to cell 'dut'
// CHECK-NEXT: 13 1
// CHECK-NOT: warning:

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, output wire y);
  assign y=a;
  specify (a=>y)=6; endspecify
endmodule
module top;
  bit a;
  wire y;
  dut u(a,y);
  initial begin #2 $sdf_annotate("delays.sdf",u); #8 a=1; end
  always @(posedge y) $display("%0d %b",$time,y);
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (IOPATH a y (1) (2) (3) (4))
      (IOPATH a y (3))))))
