// RUN: %split-file %s %t
// RUN: talos -O3 --execution-tier=native %t/design.sv -o %t.exe
// RUN: %t.exe +first=%t/absolute.sdf +second=%t/increment.sdf | FileCheck %s

// IEEE 1800-2023 32.9 (lrm-2023.txt:61498–61506): resolve the filename
// during the call and restrict the annotation to the specified instance.
// CHECK: before=11,11 absolute=24,21 increment=36,31

//--- design.sv
module sdf_leaf(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify (a => y) = 1; endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire left, right;
  sdf_leaf target(a, left), control(a, right);
  int left_at, right_at;
  always @(left) left_at = int'($time);
  always @(right) right_at = int'($time);

  initial begin
    string first, second;
    int before_left, before_right, absolute_left, absolute_right;
    if (!$value$plusargs("first=%s", first) ||
        !$value$plusargs("second=%s", second))
      $fatal(1, "SDF inputs are required");
    #10 a = 1;
    #3;
    before_left = left_at;
    before_right = right_at;
    $sdf_annotate(first, target);
    #7 a = 0;
    #6;
    absolute_left = left_at;
    absolute_right = right_at;
    $sdf_annotate(second, target);
    #4 a = 1;
    #7;
    $display("before=%0d,%0d absolute=%0d,%0d increment=%0d,%0d",
             before_left, before_right, absolute_left, absolute_right,
             left_at, right_at);
    $finish;
  end
endmodule

//--- absolute.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3:4:5))))))

//--- increment.sdf
(DELAYFILE
  (SDFVERSION "3.0")
  (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (INCREMENT (IOPATH a y (2))))))
