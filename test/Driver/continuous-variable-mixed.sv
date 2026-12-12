// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic a, v;
  logic [1:0] q[2];
  wire w;
  assign w = 1;
  assign #5 {w, q[3], v} = {a, 2'b11, a};
  initial begin
    #1 a = 0;
    #5 $display("%b %b %b %b", w, q[0], q[1], v);
    a = 1'bz;
    #6 $display("%b %b", w, v);
  end
endmodule
// CHECK: x xx xx 0
// CHECK-NEXT: 1 z
