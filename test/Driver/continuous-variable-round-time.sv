// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 100ps;
  real d = 0.15;
  logic a, b, c;
  wire x, y;
  assign #(0.15) a = 1;
  assign #(d) b = 1;
  initial #0.15 c = 1;
  assign #(0.15) x = 1;
  assign #(d) y = 1;
  initial repeat (2) begin
    #0.1 #0 $display("%b%b%b %b%b", a, b, c, x, y);
  end
endmodule
// CHECK: xxx xx
// CHECK-NEXT: 111 11
