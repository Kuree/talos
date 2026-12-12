// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  localparam logic [79:0] big = 80'h2_0000_0000_0000_0001;
  localparam logic signed [79:0] neg = -1;
  typedef struct packed {logic [3:0] hi, lo;} pair;
  pair q[0:1];
  logic [3:0] a, b;
  wire [3:0] w, n, words[0:1];

  assign #3 a[80'h1_0000_0000_0000_0001] = 1;
  assign #3 q[1].hi[big] = '1;
  assign #3 {>>{q[big].lo, b[neg +: 3]}} = 7'b1111101;
  assign #3 w[big] = '1;
  assign #3 n[neg +: 3] = 3'b101;
  assign #3 words[big] = '1;
  initial #4 $display("%b %b %b %b %b %b", a, q[1], b, w, n, words[1]);
endmodule
// CHECK: xxxx xxxxxxxx xx10 zzzz zz10 zzzz
