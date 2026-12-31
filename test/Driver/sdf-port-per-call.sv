// RUN: %split-file %s %t
// RUN: cd %t && %test-talos --test-max-sdf-cache-files=1 design.sv -o sim
// RUN: cd %t && ./sim | FileCheck %s
// RUN: cd %t && not ./sim +file=port.sdf 2>&1 | FileCheck %s --check-prefix=UNKNOWN
// RUN: cd %t && cp port.sdf path.sdf && not ./sim +changed 2>&1 | FileCheck %s --check-prefix=CHANGED

// CHECK: 27 1
// UNKNOWN: port.sdf:{{.*}}could not be read when the design was compiled
// UNKNOWN-NOT: 27 1
// CHANGED: path.sdf:{{.*}}had other contents when the design was compiled

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule
module top;
  bit a;
  wire y;
  string file;
  leaf u(a, y);
  initial begin
    #4;
    if ($test$plusargs("changed")) $sdf_annotate("path.sdf");
    if ($value$plusargs("file=%s", file)) $sdf_annotate(file);
    else $sdf_annotate("port.sdf");
    #16 a = 1;
  end
  always @(posedge y) $display("%0d %b", $time, y);
endmodule

//--- path.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (3))))))

//--- port.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (PORT a (5))))))
