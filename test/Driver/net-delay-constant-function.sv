// RUN: talos -O0 -emit-sim %s -o - | FileCheck %s

// The delay depends only on the input. The static local and result are
// assigned on every path and neither is observed (13.4.1, 13.4.2, 28.16).
`timescale 1ns/1ns
module top;
  function int latency(int n);
    int t;
    t = n + 1;
    latency = t;
  endfunction
  bit d;
  wire #(latency(1)) y;
  assign y = d;
  initial begin #4 d = 1; #3 $display("%b",y); end
  // CHECK: simulation.net.decl
  // CHECK-SAME: propagation_delays = array<i64: 2, 2, 2>
  // CHECK-NOT: simulation.net.attach_delay_evaluator
endmodule
