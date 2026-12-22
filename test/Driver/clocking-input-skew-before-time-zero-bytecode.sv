// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A clocking input samples its signal skew time units before the clocking event
// (IEEE 1800-2023 14.13). Before time zero there is no value to sample: it is
// unknown, or zero for a 2-state signal, and not the signal's initializer. From
// time 7 on, #7 samples time zero. 1step samples the Preponed region of the
// current time step (4.4.2.1), which holds the initializer at time zero.
module top;
  bit clock, state = 1;
  logic value = 1;
  logic [3:0] vector = 5;
  wire net = value;
  clocking skewed @(posedge clock);
    input #7 value, vector, state, net, sum = vector + 4'd1;
  endclocking
  clocking step @(posedge clock);
    input value;
  endclocking
  always @(skewed)
    $display("%0t: %b %b %b %b %b, %b", $time, skewed.value, skewed.vector,
             skewed.state, skewed.net, skewed.sum, step.value);
  // CHECK: 0: x xxxx 0 x xxxx, 1
  // CHECK-NEXT: 2: x xxxx 0 x xxxx, 1
  // CHECK-NEXT: 7: 1 0101 1 1 0110, 0
  // CHECK-NEXT: 9: 0 0101 1 0 0110, 0
  initial begin
    clock = 1;
    #1 clock = 0;
    #1 clock = 1;
    value = 0;
    #1 clock = 0;
    #4 clock = 1;
    #1 clock = 0;
    #1 clock = 1;
    #1 $finish;
  end
endmodule
