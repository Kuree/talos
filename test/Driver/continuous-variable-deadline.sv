// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic [3:0] src = 0;
  logic [3:0] q;
  logic [1:0] words[0:1];
  wire [3:0] w;
  assign #5 q[5:2] = src;
  assign #5 w[5:2] = src;
  assign #5 {words[2], words[1]} = src;
  initial begin
    #6 src = 4'b0011;
    #2 src = 4'b1111;
    #4 $display("pending %b %b %b", q, w, words[1]);
    #2 $display("done %b %b %b", q, w, words[1]);
  end
endmodule
// CHECK: pending 00xx 00zz 00
// CHECK-NEXT: done 11xx 11zz 11
