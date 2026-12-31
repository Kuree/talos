// RUN: %split-file %s %t
// RUN: cd %t && talos -O1 design.sv -o sim
// RUN: cd %t && ./sim +first=missing.sdf +second=valid.sdf 2>&1 | FileCheck %s --check-prefix=MISSING
// RUN: cd %t && not ./sim +first=valid.sdf +second=malformed.sdf 2>&1 | FileCheck %s --check-prefix=MALFORMED
// RUN: cd %t && not ./sim +first=valid.sdf +second=syntax.sdf 2>&1 | FileCheck %s --check-prefix=SYNTAX
// RUN: cd %t && not ./sim +first=valid.sdf +second=large.sdf 2>&1 | FileCheck %s --check-prefix=LARGE
// RUN: cd %t && not talos -DSTART design.sv -o start 2>&1 | FileCheck %s --check-prefix=START

// A file that does not exist changes nothing and gives a warning (32.3). A
// wrong file ends the simulation with the message of the compiler, because the
// design would run with wrong delays.
// MISSING: missing.sdf: warning: could not open SDF annotation input
// MISSING-NEXT: first 14
// MISSING-NEXT: second 22
// MALFORMED: first 12
// MALFORMED-NEXT: error: malformed.sdf:3:51: invalid SDF delay value (status 16)
// MALFORMED-NOT: {{.}}
// SYNTAX: first 12
// SYNTAX-NEXT: error: syntax.sdf:1:1: unterminated SDF list (status 16)
// SYNTAX-NOT: {{.}}
// LARGE: first 12
// LARGE-NEXT: error: large.sdf:3:51: SDF INCREMENT makes the delay too large (status 16)
// LARGE-NOT: {{.}}
// START: malformed.sdf:3:51: error: invalid SDF delay value
// START-NOT: {{.}}

//--- design.sv
`timescale 1ns/1ns
module sdf_leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 4; endspecify
endmodule

module top;
  bit a;
  wire y;
  sdf_leaf u(a, y);
  string first, second;
`ifdef START
  initial $sdf_annotate("malformed.sdf", u);
`else
  initial begin
    if (!$value$plusargs("first=%s", first) ||
        !$value$plusargs("second=%s", second))
      $fatal(1, "SDF paths are required");
    $sdf_annotate(first, u);
    #10 a = 1;
    @(y) $display("first %0d", $time);
    $fflush();
    #(20 - $time) $sdf_annotate(second, u);
    a = 0;
    @(y) $display("second %0d", $time);
  end
`endif
endmodule

//--- malformed.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (9)) (IOPATH a y (bad))))))

//--- syntax.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)

//--- large.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1s)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (9))) (INCREMENT (IOPATH a y (9223))))))

//--- valid.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (2))))))
