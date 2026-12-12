// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  wire [3:0] q;
  wire [1:0] words[0:1];
  logic [3:0] src = 0;
  assign #3 q[5:-2] = 8'h59;
  assign #5 words[-1:0] = '{src[3:2], src[1:0]};
  initial begin
    #6 src = 4'b0011;
    #2 src = 4'b1111;
    #4 $display("%b %b", q, words[0]);
    #2 $display("%b %b", q, words[0]);
  end
endmodule
// CHECK: 0110 00
// CHECK-NEXT: 0110 11
