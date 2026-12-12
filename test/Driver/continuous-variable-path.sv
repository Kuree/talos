// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

`timescale 1ns/1ns
module cell_with_path(input wire a, output wire y, z, output logic v, u);
  assign #2 {y, v} = {a, a};
  assign {z, u} = {a, a};
  specify
    (a => y) = 6;
    (a => z) = 6;
  endspecify
endmodule

module top;
  bit a;
  wire y, z, v, u;
  cell_with_path dut(a, y, z, v, u);
  initial begin
    #10 a = 1;
    #1 $display("early %b%b %b%b", y, z, v, u);
    #2 $display("middle %b%b %b%b", y, z, v, u);
    #4 $display("late %b%b %b%b", y, z, v, u);
  end
endmodule
// CHECK: early 00 01
// CHECK-NEXT: middle 00 11
// CHECK-NEXT: late 11 11
