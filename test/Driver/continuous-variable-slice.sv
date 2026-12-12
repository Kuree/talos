// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic [3:0] a[0:1], b[1:0], c[0:1];
  wire [3:0] w[0:1];
  assign #3 a[1:2] = '{4'h5, 4'h3};
  assign #3 b[2:1] = '{4'h6, 4'h7};
  assign #3 {>>{c[-1:0]}} = 8'ha2;
  assign #3 w[-1:0] = '{4'h4, 4'h9};
  initial #1 $display("early %b %b %b", a[1], b[1], c[0]);
  initial #4 $display("%b %b %b %b %b", a[0], a[1], b[1], c[0], w[0]);
endmodule
// CHECK: early xxxx xxxx xxxx
// CHECK-NEXT: xxxx 0101 0111 0010 1001
