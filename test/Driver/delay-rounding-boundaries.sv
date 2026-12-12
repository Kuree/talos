// RUN: talos -O3 %s -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

`timescale 1ns/1ns
module top;
  real small_delay = 0.49999999999999994;
  real odd = 4503599627370497.0;
  bit a, b, c, d, tick;
  wire x, y;
  assign #(0.49999999999999994) a = 1;
  assign #(small_delay) b = 1;
  assign #(4503599627370497.0) x = 1;
  assign #(odd) y = 1;
  initial #(4503599627370497.0) c = 1;
  initial #(odd) d = 1;
  initial #4503599627370497 tick = 1;
  initial #0 $display("start %b%b", a, b);
  always @(posedge tick) #0 $display("%0d %b%b %b%b", $time, x, y, c, d);
endmodule
// CHECK: start 11
// CHECK-NEXT: 4503599627370497 11 11
