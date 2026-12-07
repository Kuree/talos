// RUN: %split-file %s %t
// RUN: talos -O3 --vpi=full --compile-threads=2 %t/design.sv -o %t.exe
// RUN: %t.exe +abs=%t/absolute.sdf +inc=%t/increment.sdf | FileCheck %s --match-full-lines

// IEEE 1800-2023 32.5–32.6 (lrm-2023.txt:61316–61319, 61372–61377):
// each call updates the current bank. A drive already queued retains its
// deadline, while a later drive uses the new bank.
// CHECK: pending=14,14
// CHECK-NEXT: absolute=22,24
// CHECK-NEXT: repeated=38,34
// CHECK-NEXT: before-active=42,44
// CHECK-NEXT: after-active=52,54
// CHECK-NEXT: subsequent=64,64

//--- design.sv
module sdf_leaf(input wire a, output wire y);
  timeunit 1ns; timeprecision 1ns;
  assign y = a;
  specify (a => y) = 4; endspecify
endmodule

module top;
  timeunit 1ns; timeprecision 1ns;
  bit a;
  wire left, right;
  sdf_leaf u(a, left), u2(a, right);
  int left_at, right_at;
  always @(left) left_at = int'($time);
  always @(right) right_at = int'($time);

  initial begin
    string absolute, increment;
    if (!$value$plusargs("abs=%s", absolute) ||
        !$value$plusargs("inc=%s", increment))
      $fatal(1, "SDF paths are required");
    #10 a = 1;
    #2 $sdf_annotate(absolute, u);
    #4 $display("pending=%0d,%0d", left_at, right_at);
    #4 a = 0;
    #5 $display("absolute=%0d,%0d", left_at, right_at);
    repeat (3) $sdf_annotate(increment, u);
    #5 a = 1;
    #9 $display("repeated=%0d,%0d", left_at, right_at);
    #1;
    $sdf_annotate(absolute, u);
    a = 0;
    #5 $display("before-active=%0d,%0d", left_at, right_at);
    #5 a = 1;
    #0 $sdf_annotate(increment, u);
    #5 $display("after-active=%0d,%0d", left_at, right_at);
    #5 a = 0;
    #5 $display("subsequent=%0d,%0d", left_at, right_at);
    $finish;
  end
endmodule

//--- absolute.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (1:2:3))))))

//--- increment.sdf
(DELAYFILE (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "sdf_leaf") (INSTANCE)
    (DELAY (INCREMENT (IOPATH a y (2))))))
