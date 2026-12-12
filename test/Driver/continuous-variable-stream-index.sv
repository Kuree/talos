// RUN: talos -O3 --vpi=off %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s

// A streaming with range reports out-of-bounds indices (LRM 18892-18896).
module top;
  logic [3:0] words[0:2];
  assign #3 {>>{words with [80'h10_0000_0000_0000_0001]}} = 4'ha;
  initial #5 $display("%b", words[1]);
endmodule
// CHECK: streaming with fixed array range is out of bounds
