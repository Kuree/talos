// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.16.2: when several synchronous drives of one clocking
// output mature together, the last value is the only value driven, so the
// output never shows an earlier one. Each output here takes two drives in one
// time step: a known value then X, and X then a known value. Both last values
// equal the outputs' initial values, so neither output changes.

module top;
  bit clk;
  logic p = 1'bx, q = 1'b1;
  int changes;
  clocking cb @(posedge clk); output #2 p, q; endclocking
  always @(p or q) changes++;
  initial #5 clk = 1;
  initial begin
    #2;
    cb.p <= 1'b1;
    cb.p <= 1'bx;
    cb.q <= 1'bx;
    cb.q <= 1'b1;
    #8 $display("p=%b q=%b changes=%0d", p, q, changes);
  end
endmodule

// CHECK: p=x q=1 changes=0
