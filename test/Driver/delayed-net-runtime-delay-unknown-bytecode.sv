// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The driver of a net with a delay is unknown until its first update (IEEE
// 1800-2023 6.7.1, 10.3.3), also when the delay is a variable.
module top;
  int delay = 5;
  bit source = 1;
  wire #(delay) target;
  assign target = source;
  // CHECK: x
  initial #1 $display("%b", target);
  // CHECK-NEXT: 1
  initial #6 $display("%b", target);
endmodule
