// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && ./native | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o bytecode && ./bytecode | FileCheck %s

// Match the edge, bit and condition before applying the increment
// (30.5.1, 32.4.1). The delayed NBA uses the annotation at its update.
// CHECK: 9 10
// CHECK-NEXT: 13 11
// CHECK-NEXT: 25 01
// CHECK-NEXT: 28 00

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, g, d, output logic [1:0] y=0);
  always @(posedge a) y<=#4 {2{d}};
  specify
    if(g) (posedge a => (y[1]:d))=8;
    ifnone (a => y[1])=9;
    (a=>y[0])=8;
  endspecify
endmodule
module top;
  bit a,g=1,d=1;
  wire [1:0] y;
  dut u(a,g,d,y);
  always @(y) if ($time) $display("%0d %b",$time,y);
  initial begin
    #5 a=1;
    #2 $sdf_annotate("cond.sdf",u);
    #8 a=0; g=0; d=0;
    #5 a=1;
  end
endmodule

//--- cond.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE
      (COND g (IOPATH (posedge a) y[1] (3)))
      (CONDELSE (IOPATH a y[1] (5))))
      (INCREMENT (COND g (IOPATH (posedge a) y[1] (-4)))))))
