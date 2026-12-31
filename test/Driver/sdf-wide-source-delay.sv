// RUN: %split-file %s %t
// RUN: cd %t && talos design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -DLATE design.sv -o sim && ./sim | FileCheck %s --check-prefix=NEW
// RUN: cd %t && talos -DLABEL design.sv -o sim && ./sim | FileCheck %s --check-prefix=NEW

// CHECK: 23 1
// CHECK-NEXT: 43 0
// NEW: 26 1
// NEW-NEXT: 46 0

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire y);
  assign y = a;
`ifdef LABEL
  specparam [65536:0] D = 3;
  specify (a => y) = D; endspecify
`else
  specify (a => y) = (65537'd3, 80000'sd3); endspecify
`endif
endmodule

module top;
  bit a;
  wire y;
  leaf u(a, y);
`ifdef LATE
  initial #4 $sdf_annotate("path.sdf");
`elsif LABEL
  initial $sdf_annotate("label.sdf");
`endif
  initial begin
    #20 a = 1;
    #20 a = 0;
    #10;
  end
  always @(y) if ($time >= 20) $display("%0d %b", $time, y);
endmodule

//--- path.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (6))))))

//--- label.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u) (LABEL (ABSOLUTE (D 6)))))
