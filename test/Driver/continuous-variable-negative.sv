// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 1ns;
  int d = -1;
  logic a, b, c;
  wire x, y;
  assign #(-2) a = 1;
  assign #(d) b = 1;
  assign #(-1.5) c = 1;
  assign #(-2) x = 1;
  assign #(d) y = 1;
  initial begin
    #1 $display("%b%b%b %b%b", a, b, c, x, y);
    $finish;
  end
endmodule
// CHECK: xxx 11
