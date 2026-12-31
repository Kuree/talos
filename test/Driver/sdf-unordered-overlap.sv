// RUN: cd %S && talos %s -o %t && %t | FileCheck %s

`timescale 1ns / 1ns

module sdf_unordered_leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 9; endspecify
endmodule

module sdf_unordered_annotator;
  initial
    $sdf_annotate("Inputs/sdf-unordered-increment.sdf",
                  $root.sdf_unordered_overlap.dut);
endmodule

module sdf_unordered_overlap;
  bit a;
  wire y;
  initial #20 a = 1;
  always @(posedge y) $display("%0d", $time);
  sdf_unordered_leaf dut(a, y);
  sdf_unordered_annotator first();
  sdf_unordered_annotator second();
endmodule

// Both increments run in their own blocks (32.5, 32.6).
// CHECK: 33
