// RUN: %split-file %s %t
// RUN: cd %t/now && talos -emit-slang ../design.sv -o - | FileCheck %s --check-prefix=NOW
// RUN: cd %t/now && talos ../design.sv -o ../sim && ../sim | FileCheck %s
// RUN: cd %t/changed && not ../sim 2>&1 | FileCheck %s --check-prefix=CHANGED

// Ports keep their collapsed nets if the file of a later annotation has no
// interconnect delay at compile time (23.3.3.7, 32.9). If the file that the
// simulation reads delays a port nevertheless, the simulation stops.
// NOW-NOT: sdf_interconnect
// CHECK: 23 1
// CHANGED: error: delays.sdf:3:{{[0-9]+}}: SDF file "delays.sdf" delays port 'top.u.a', but the file had other contents when the design was compiled

//--- design.sv
`timescale 1ns/1ns
module cell_(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 1; endspecify
endmodule
module top;
  logic a = 0;
  wire y;
  cell_ u(a, y);
  always @(posedge y) $display("%0d %b", $time, y);
  initial begin
    #4 $sdf_annotate("delays.sdf");
    #16 a = 1;
  end
endmodule

//--- now/delays.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (3))))))

//--- changed/delays.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (PORT u.a (3))))))
