// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A sequential primitive keeps its own state (IEEE 1800-2023 29.6): an input
// change that leaves it alone does not cancel an update still waiting for a delay.
primitive dff(q, c, d);
  output reg q;
  input c, d;
  initial q = 0;
  table
    r 0 : ? : 0;
    r 1 : ? : 1;
    f ? : ? : -;
    ? * : ? : -;
  endtable
endprimitive
module top;
  bit clock, data = 1;
  wire own;
  wire #5 net;
  dff #5 first(own, clock, data);
  dff second(net, clock, data);
  initial begin
    // CHECK: 0 x
    #1 $display("%b %b", own, net);
    #9 clock = 1;
    // Neither primitive changes its output for this change.
    #2 data = 0;
    // CHECK-NEXT: 0 0
    #2 $display("%b %b", own, net);
    // CHECK-NEXT: 1 1
    #2 $display("%b %b", own, net);
  end
endmodule
