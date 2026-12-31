// RUN: %split-file %s %t && talos -O3 %t/design.sv -o %t.sim && %t.sim +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %t/design.sv -o %t.bc && %t.bc +sdf=%t/late.sdf | FileCheck %s

// The IOPATH for a changes both conditional paths. The path from b
// keeps its original delay, even in the same declaration (32.4.1).
// CHECK: 11 1
// CHECK-NEXT: 20 0
// CHECK-NEXT: 34 1
// CHECK-NEXT: 44 0
// CHECK-NEXT: 53 1

//--- late.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3) (4))))))

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, b, g, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge a or posedge b) put(d);
  specify
    if (g) (posedge a, b *> (y : d)) = (6,6,6,6,6,6);
    if (!g) (posedge a, b *> (y : d)) = (8,8,8,8,8,8,8,8,8,8,8,8);
  endspecify
endmodule

module top;
  bit a, b, g, d = 1;
  wire y;
  dut u(a, b, g, d, y);
  always @(y) if ($time) $display("%0d %b", $time, y);
  initial begin
    string sdf;
    if (!$value$plusargs("sdf=%s", sdf)) $fatal;
    #2 g = 1;
    #3 a = 1;
    #7 {a, d} = 0;
    #1 $sdf_annotate(sdf, u);
    #3 a = 1;
    #8 {a, g} = 0; d = 1;
    #2 b = 1;
    #12 d = 0;
    #2 a = 1;
    #8 a = 0; d = 1;
    #2 a = 1;
    #10;
  end
endmodule
