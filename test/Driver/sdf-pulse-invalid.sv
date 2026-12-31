// RUN: %split-file %s %t
// RUN: cd %t && not talos --timing=typ -emit-slang input.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=PERCENT
// RUN: cd %t && not talos -DBAD_GROUP -emit-slang input.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=GROUP
// RUN: cd %t && not talos -DBAD_EDGE -emit-slang input.sv -o /dev/null 2>&1 | FileCheck %s --check-prefix=EDGE

// PERCENT: error: an SDF pulse percentage must be 0 to 100
// GROUP: error: an SDF path delay takes one or two pulse limits
// EDGE: error: only the input of an SDF path can have an edge

//--- input.sv
`timescale 1ns / 1ps
module top(input a, output y);
  assign y = a;
  specify
    (a => y) = 1;
  endspecify
`ifdef BAD_GROUP
  initial $sdf_annotate("bad-group.sdf");
`elsif BAD_EDGE
  initial $sdf_annotate("bad-edge.sdf");
`else
  initial $sdf_annotate("bad-percent.sdf");
`endif
endmodule

//--- bad-percent.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (PATHPULSEPERCENT a y (100.0001:25:50)))))

//--- bad-group.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y ((5)))))))

//--- bad-edge.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a (posedge y) (5))))))
