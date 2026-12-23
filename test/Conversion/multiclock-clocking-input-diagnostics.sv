// RUN: not talos -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DSECOND -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DEDGES -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DINPUTS -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -DIMPLICATION -emit-sim %s 2>&1 | FileCheck %s
// RUN: talos -DSAME -emit-sim %s -o /dev/null

// A change of a clocking input is not the event of its clocking block, nor a
// change of another input of the block, although all of them occur in the same
// time step (IEEE 1800-2023 14.13, 16.13.1).
// CHECK: error: multi-clock sequence stages require one direct addressable edge clock
module top(input logic clk, x, y, q);
  clocking cb @(posedge clk);
    input x, y;
  endclocking
`ifdef SAME
  cover property (@(posedge cb.x) q ##1 @(posedge cb.x) q);
`elsif SECOND
  cover property (@(posedge clk) q ##1 @(posedge cb.x) q);
`elsif EDGES
  cover property (@(posedge cb.x) q ##1 @(negedge cb.x) q);
`elsif INPUTS
  cover property (@(posedge cb.x) q ##1 @(posedge cb.y) q);
`elsif IMPLICATION
  cover property (@(posedge cb.x) q |=> @(posedge clk) q);
`else
  cover property (@(posedge cb.x) q ##1 @(posedge clk) q);
`endif
endmodule
