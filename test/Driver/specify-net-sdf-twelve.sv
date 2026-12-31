// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bc && ./bc | FileCheck %s

// Fields 3 through 6 retain distinct delays on a wire (32.8, Table 32-4).
// CHECK: 23 z
// CHECK-NEXT: 44 1
// CHECK-NEXT: 65 z
// CHECK-NEXT: 86 0

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule
module top;
  logic a = 0;
  wire y;
  dut u(a,y);
  always @(y) if ($time>10) $display("%0d %b",$time,y);
  initial begin
    #10 $sdf_annotate("twelve.sdf",u);
    #10 a='z; #20 a=1; #20 a='z; #20 a=0;
  end
endmodule

//--- twelve.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (IOPATH a y (1) (2) (3) (4) (5) (6) (7) (8) (9) (10) (11) (12))))))
