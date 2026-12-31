// RUN: %split-file %s %t
// RUN: cd %t && not talos -DSOURCES design.sv -o x 2>&1 | FileCheck %s --check-prefix=SOURCES
// RUN: cd %t && not talos -DNESTED design.sv -o x 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: cd %t && not talos -DINOUT design.sv -o x 2>&1 | FileCheck %s --check-prefix=INOUT
// RUN: cd %t && talos -DLATE -DSOURCES design.sv -o s && not ./s 2>&1 | FileCheck %s --check-prefix=SOURCES
// RUN: cd %t && talos -DLATE -DNESTED design.sv -o n && not ./n 2>&1 | FileCheck %s --check-prefix=NESTED
// RUN: cd %t && talos -DLATE -DINOUT design.sv -o i && not ./i 2>&1 | FileCheck %s --check-prefix=LATE-INOUT
// RUN: cd %t && not talos -DUNPACKED design.sv -o x 2>&1 | FileCheck %s --check-prefix=INOUT

// These interconnect delays are refused, at the start as well as later, and
// never applied with wrong times (32.4.4).
// SOURCES: error: {{(.*: )?}}an SDF INTERCONNECT delay from one of several sources of a net is not supported
// SOURCES-NOT: finished
// NESTED: error: {{(.*: )?}}SDF delays to two ports along one connection are not supported
// NESTED-NOT: finished
// INOUT: inout.sdf:3:{{[0-9]+}}: error: an SDF interconnect delay needs an input port of an integral type
// LATE-INOUT: error: inout.sdf:3:{{[0-9]+}}: an SDF interconnect delay needs an input port of an integral type
// LATE-INOUT-NOT: finished

//--- design.sv
`timescale 1ns/1ns
module source(input wire i, output wire o); assign o = i; endmodule
module load(input wire i); endmodule
module outer(input wire i); load x(i); endmodule
module both(inout wire i); endmodule
module list(input logic [99:0] i [0:1]); endmodule
module top;
  logic a = 0;
  wire n;
  source s(a, n);
`ifdef SOURCES
  source t(a, n);
  load l(n);
  `define FILE "sources.sdf"
`endif
`ifdef NESTED
  outer l(n);
  `define FILE "nested.sdf"
`endif
`ifdef INOUT
  both l(n);
  `define FILE "inout.sdf"
`endif
`ifdef UNPACKED
  logic [99:0] values [0:1];
  list l(values);
  `define FILE "inout.sdf"
`endif
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate(`FILE);
    #1 $display("finished");
  end
endmodule

//--- sources.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (INTERCONNECT s/o l/i (5))))))

//--- nested.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (PORT l/i (5)) (PORT l/x/i (7))))))

//--- inout.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (PORT l/i (5))))))
