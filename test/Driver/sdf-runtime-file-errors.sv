// RUN: %split-file %s %t
// RUN: talos -O1 %t/design.sv -o %t.exe
// RUN: %t.exe +missing=%t/missing.sdf +bad=%t/malformed.sdf +syntax=%t/syntax.sdf +valid=%t/valid.sdf > %t.stdout 2> %t.stderr
// RUN: FileCheck %s --check-prefix=OUT --match-full-lines < %t.stdout
// RUN: FileCheck %s --check-prefix=WARN --match-full-lines < %t.stderr

// IEEE 1800-2023 32.3 (lrm-2023.txt:60954–60965): warn about the bad
// input and retain all previous values. The malformed file includes a valid
// record before its invalid field, so committing during parsing fails here.
// WARN-NOT: warning:
// WARN: {{.*}}missing.sdf: warning: could not open SDF annotation input
// WARN-NEXT: {{.*}}malformed.sdf:3:39: warning: invalid runtime SDF delay value
// WARN-NEXT: {{.*}}syntax.sdf:1:1: warning: unterminated SDF list
// WARN-NOT: warning:
// OUT-NOT: after-
// OUT: after-missing=14
// OUT-NEXT: after-malformed=24
// OUT-NEXT: after-syntax=34
// OUT-NEXT: after-valid=42
// OUT-NOT: after-

//--- design.sv
module sdf_leaf(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify (a => y) = 4; endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire y;
  sdf_leaf u(a, y);
  int arrived;
  always @(y) arrived = int'($time);

  initial begin
    string missing, bad, syntax, valid;
    if (!$value$plusargs("missing=%s", missing) ||
        !$value$plusargs("bad=%s", bad) ||
        !$value$plusargs("syntax=%s", syntax) ||
        !$value$plusargs("valid=%s", valid))
      $fatal(1, "SDF paths are required");
    $sdf_annotate(missing, u);
    #10 a = 1;
    #5 $display("after-missing=%0d", arrived);
    $sdf_annotate(bad, u);
    #5 a = 0;
    #5 $display("after-malformed=%0d", arrived);
    $sdf_annotate(syntax, u);
    #5 a = 1;
    #5 $display("after-syntax=%0d", arrived);
    $sdf_annotate(valid, u);
    #5 a = 0;
    #5 $display("after-valid=%0d", arrived);
    $finish;
  end
endmodule

//--- malformed.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (9)) (IOPATH a y (bad))))))

//--- syntax.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)

//--- valid.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (2))))))
