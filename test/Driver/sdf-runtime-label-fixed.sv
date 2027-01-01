// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o native && not ./native 2>&1 | FileCheck %s

// The delay of the gate has used the specparam already, so LABEL can't change it
// during simulation (32.4.3).
// CHECK: delays.sdf:2:{{[0-9]+}}: error: SDF LABEL cannot change specparam 'CAP' during simulation: it is used outside of module path delays
// CHECK-NOT: finished

//--- design.sv
`timescale 1ns/1ns
module cell_(input wire a, output wire y);
  specparam CAP = 2;
  buf #CAP (y, a);
  specify (a => y) = CAP; endspecify
endmodule
module top;
  logic a = 0;
  wire y;
  cell_ u(a, y);
  initial begin
    #4 $sdf_annotate("delays.sdf");
    #1 $display("finished");
  end
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_") (INSTANCE u) (LABEL (ABSOLUTE (CAP (4))))))
