// XFAIL: *
// Runtime SDF LABEL reevaluation is parked for 0.4.0.
// IEEE 1800-2023 32.4.3 (lrm-2023.txt:61166–61173) requires the delay
// expression to be reevaluated after LABEL changes its specparam.
// RUN: %split-file %s %t
// RUN: talos -O0 --compile-threads=1 --vpi=off --execution-tier=bytecode %t/design.sv -o %t.exe
// RUN: %t.exe +sdf=%t/label.sdf | FileCheck %s --match-full-lines
// CHECK: rise=14

//--- design.sv
module sdf_label_cell(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify
    specparam DELAY = 1;
    (a => y) = DELAY;
  endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire y;
  sdf_label_cell u(a, y);
  always @(posedge y) $display("rise=%0d", $time);
  initial begin
    string path;
    if (!$value$plusargs("sdf=%s", path))
      $fatal(1, "SDF path is required");
    #2 $sdf_annotate(path, u);
    #8 a = 1;
    #6 $finish;
  end
endmodule

//--- label.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_label_cell") (INSTANCE)
    (LABEL (ABSOLUTE (DELAY 4)))))
