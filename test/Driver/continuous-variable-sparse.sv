// RUN: talos -O3 --vpi=off %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

module top;
  logic [3:0] q;
  bit [1:0] src = 2'b01;
  int pulses;
  assign #4 {q[3], q[0]} = src;
  always @(posedge (q[3] & q[0])) pulses++;

  initial begin
    #6 src = 2'b10;
    #1 q[2:1] = 2'b11;
    #4 $display("q=%b pulses=%0d", q, pulses);
  end
endmodule
// CHECK: q=1110 pulses=0
