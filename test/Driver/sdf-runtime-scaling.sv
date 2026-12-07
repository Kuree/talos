// RUN: %split-file %s %t
// RUN: cd %t && talos -O1 design.sv -o %t.exe
// RUN: %t.exe +file=%t/scaled.sdf | FileCheck %s --match-full-lines

// IEEE 1800-2023 32.9 (lrm-2023.txt:61514–61538, 61555–61565): the scale
// factor belongs to the selected destination corner. FROM_TYPICAL and
// FROM_MAXIMUM draw their unscaled values from the specified source corner.
// CHECK: maximum=44,44 minimum=27,27

//--- design.sv
module sdf_scaled_leaf(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify (a => y) = 1; endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire frozen_max_y, live_max_y, frozen_min_y, live_min_y;
  sdf_scaled_leaf frozen_max(a, frozen_max_y), live_max(a, live_max_y);
  sdf_scaled_leaf frozen_min(a, frozen_min_y), live_min(a, live_min_y);
  int frozen_max_at, live_max_at, frozen_min_at, live_min_at;
  always @(posedge frozen_max_y) frozen_max_at = int'($time);
  always @(posedge live_max_y) live_max_at = int'($time);
  always @(posedge frozen_min_y) frozen_min_at = int'($time);
  always @(posedge live_min_y) live_min_at = int'($time);

  initial begin
    string filename;
    $sdf_annotate("scaled.sdf", frozen_max, , , "MAXIMUM", "2.5:3:8.25",
                  "FROM_TYPICAL");
    $sdf_annotate("scaled.sdf", frozen_min, , , "MINIMUM", "2.5:3:8.25",
                  "FROM_MAXIMUM");
    if (!$value$plusargs("file=%s", filename))
      $fatal(1, "SDF path is required");
    #2;
    $sdf_annotate(filename, live_max, , , "MAXIMUM", "2.5:3:8.25",
                  "FROM_TYPICAL");
    $sdf_annotate(filename, live_min, , , "MINIMUM", "2.5:3:8.25",
                  "FROM_MAXIMUM");
    #8 a = 1;
    #40 $display("maximum=%0d,%0d minimum=%0d,%0d", frozen_max_at,
                 live_max_at, frozen_min_at, live_min_at);
    $finish;
  end
endmodule

//--- scaled.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_scaled_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (2.25:4.125:6.75))))))
