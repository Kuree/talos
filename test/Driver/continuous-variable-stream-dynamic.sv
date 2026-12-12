// RUN: talos -O3 --vpi=off %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: %t | FileCheck %s --match-full-lines

module top;
  int k = 1;
  logic [3:0] q[0:2];
  logic tag;
  assign #4 {>>{tag, q with [k+:2]}} = 9'h15a;
  initial #1 $display("%b %h%h%h", tag, q[0], q[1], q[2]);
endmodule
// WARN: warning: continuous assignment delay is ignored for a dynamic streaming range
// CHECK: 1 x5a
