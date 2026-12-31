// RUN: %split-file %s %t && talos -O3 %t/design.sv -o %t.sim && %t.sim +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %t/design.sv -o %t.bc && %t.bc +sdf=%t/late.sdf | FileCheck %s

// Both edges share an output. Adding writable delays for one must preserve
// the destination of the other.
// CHECK: 11 1
// CHECK-NEXT: 20 0
// CHECK-NEXT: 25 1

//--- late.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3) (4))))))

//--- design.sv
`timescale 1ns/1ns
module dut(input wire a, b, g, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(edge a) if (g) put(a ^ b);
  specify
    (posedge a => (y : d)) = 6;
    (negedge a => (y : a)) = 8;
  endspecify
endmodule

module top;
  bit a, b, g, d = 1;
  wire y;
  dut u(a, b, g, d, y);
  always @(y) if ($time > 0) $display("%0d %b", $time, y);
  initial begin
    string sdf;
    if (!$value$plusargs("sdf=%s", sdf)) $fatal;
    #2 g = 1;
    #3 a = 1;
    #8 $sdf_annotate(sdf, u);
    #3 a = 0;
    #6 a = 1;
    #10;
  end
endmodule
