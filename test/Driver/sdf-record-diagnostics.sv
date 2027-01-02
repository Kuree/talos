// RUN: %split-file %s %t
// RUN: cd %t && talos -emit-talos design.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: cd %t && not talos -DBAD design.sv -o sim 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: cd %t && talos -DBAD -DLATE design.sv -o sim && not ./sim 2>&1 | FileCheck %s --check-prefix=BAD
// RUN: cd %t && talos -emit-talos dup.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=DUP

// WARN: second.sdf:3:{{[0-9]+}}: warning: SDF IOPATH matches no module path
// WARN-NEXT: second.sdf:4:{{[0-9]+}}: warning: SDF PORT names no input port '{{x+}}...
// WARN-NOT: {{.}}
// BAD: bad.sdf:3:{{[0-9]+}}: error: invalid SDF delay value
// BAD-NOT: {{.}}
// DUP-NOT: included from
// DUP: dup.svh:6:5: warning: duplicate timing path [-Wdup-timing-path]
// DUP-NOT: {{.}}

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule
module top;
  bit a;
  wire y;
  leaf u(a, y);
  initial begin
`ifdef LATE
    #1;
`endif
`ifdef BAD
    $sdf_annotate("bad.sdf");
`else
    $sdf_annotate("first.sdf");
    $sdf_annotate("second.sdf");
`endif
  end
endmodule

//--- first.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (6))))))

//--- second.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (COND g (IOPATH missing y (3)))
      (PORT xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx (3))))))

//--- bad.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (oops)) (IOPATH a y (-6))))))

//--- dup.sv
`include "dup.svh"

//--- dup.svh
`define DUP(v) if (g && a) (posedge a *> (v[1:0] : d[1:0])) = 3;
module top(input wire a, g, input wire [3:0] d, output logic [3:0] y);
  always @(posedge a) y = d;
  specify
    if (g) (posedge a *> (y : d)) = 6;
    `DUP(y)
  endspecify
endmodule
