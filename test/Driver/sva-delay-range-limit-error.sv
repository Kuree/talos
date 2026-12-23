// RUN: not talos -O0 --execution-tier=bytecode %s -o %t 2>&1 | FileCheck %s

// IEEE 1800-2023 16.7: two nested ranges of this size have more states than the
// property automaton can execute. The refusal is quick.
// CHECK: sva-delay-range-limit-error.sv":[[#@LINE+3]]:35): error: SVA property operator 'not' currently requires
module top;
  bit clk, a, b, c;
  assert property (@(posedge clk) not (a ##[1:400] (b ##[1:400] c)));
endmodule
