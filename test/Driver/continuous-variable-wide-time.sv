// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  timeunit 1ns;
  timeprecision 1ns;
  localparam logic [79:0] big = 80'h1_0000_0000_0000_0002;
  logic [79:0] d = big;
  logic a, b, c;
  wire x, y;
  assign #(big) a = 1;
  assign #(d) b = 1;
  assign #(80'hx_0000_0000_0000_0002) c = 1;
  assign #(80'h1_0000_0000_0000_0002) x = 1;
  assign #(d) y = 1;
  initial begin
    #1 $display("%b%b%b %b%b", a, b, c, x, y);
    #2 $display("%b%b%b %b%b", a, b, c, x, y);
    $finish;
  end
endmodule
// CHECK: xx1 zz
// CHECK-NEXT: xx1 zz
