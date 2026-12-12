// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic v;
  wire [1:0] q;
  bit [2:0] src = 3'b001;
  int pulses;
  assign #4 {q[1], v, q[0]} = src;
  always @(posedge (&q)) pulses++;
  initial begin
    #6 src = 3'b110;
    #6 $display("%0d %b %b", pulses, q, v);
  end
endmodule
// CHECK: 0 10 1
