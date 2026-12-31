// RUN: not talos --std=1800-2023 -O0 %s -o %t 2>&1 | FileCheck %s

// The sampled value of a whole structure with an associative array is refused
// instead of its current value (IEEE 1800-2023 16.5.1).
module top;
  typedef struct { int x; int m[int]; } S;
  bit c;
  S a, b;
  // CHECK: error: can't sample a value with members of dynamic size or class type
  assert property (@(posedge c) a == b);
endmodule
