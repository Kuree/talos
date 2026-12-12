// RUN: talos -O3 --execution-tier=bytecode %s -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

`timescale 1ns/1ps
module scaled;
  bit [79:0] count = 80'd10000000000000000;
  bit [79:0] huge = 80'h10000000000000001;
  bit a, b, c, d;
  assign #(80'd10000000000000000) a = 1;
  assign #(count) b = 1;
  assign #(80'h10000000000000001) c = 1;
  assign #(huge) d = 1;
endmodule

`timescale 1ps/1ps
module top;
  scaled u();
  real delay = 1.0e19;
  bit a, b;
  initial #(1.0e19) a = 1;
  initial #(delay) b = 1;
  always @(posedge a or posedge b or posedge u.a or posedge u.b or
           posedge u.c or posedge u.d)
    #0 $display("%0d %b%b %b%b %b%b", $time, a, b, u.a, u.b, u.c, u.d);
endmodule
// CHECK: 10000000000000000000 11 11 00
// CHECK-NEXT: 18446744073709551615 11 11 11
