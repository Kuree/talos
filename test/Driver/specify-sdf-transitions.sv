// RUN: %split-file %s %t && talos -O3 %t/design.sv -o %t.sim && %t.sim +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %t/design.sv -o %t.bc && %t.bc +sdf=%t/late.sdf | FileCheck %s

// A six-value increment of the original twelve delays changes 0->Z by
// the third value and Z->X by the minimum of the fourth and sixth (32.8).
// CHECK: 12 z
// CHECK-NEXT: 32 x

//--- late.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (INCREMENT (IOPATH a y (1) (2) (3) (4) (5) (6))))))

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, d, output logic y = 0);
  always @(posedge a) y = d;
  specify (posedge a => (y : d)) = (2,2,4,2,2,2,2,2,2,2,2,8); endspecify
endmodule

module top;
  bit a;
  logic d = 1'bz;
  wire y;
  dut u(a, d, y);
  always @(y) if ($time) $display("%0d %b", $time, y);
  initial begin
    string sdf;
    if (!$value$plusargs("sdf=%s", sdf)) $fatal;
    #2 $sdf_annotate(sdf, u);
    #3 a = 1;
    #10 a = 0; d = 1'bx;
    #5 a = 1;
    #20;
  end
endmodule
