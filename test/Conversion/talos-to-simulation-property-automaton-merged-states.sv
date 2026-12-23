// RUN: talos -emit-sim %s | FileCheck %s

// The monitor of a nested property keeps a counter for each state of the
// automaton. States that no later letter tells apart, which differ only in how
// the property was written, share one: `b or b` is `b`, and the bounds of the
// `within` do not change what is left to match.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-COUNT-84: simulation.ref.alloc
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.assert.sampled_read
module top(input bit clk, a, b, c, rst);
  default clocking @(posedge clk); endclocking
  assert property (accept_on (rst)
      (((a and a) within (!a ##0 1'b1)) |->
       (((c ##[0:2] !c) ##1 (!c ##[1:2] !b)) |=>
        strong((b or b) within (1'b1 ##[1:2] 1'b1)))));
endmodule
