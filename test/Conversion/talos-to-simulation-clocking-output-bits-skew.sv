// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.4, 14.16: a clocking output with an explicit skew can be
// associated with bits of a net and drives only those bits. It used to be
// refused: the skew was counted as a second output expression.

module top;
  bit clk;
  wire [7:0] n;
  clocking cb @(posedge clk);
    output #1 bits = n[5:4];
  endclocking
  initial cb.bits <= 2'b10;
endmodule

// CHECK: simulation.driver.decl {{.*}} hierarchy "top.n" debug "clocking output" <{driven_low = 4 : i64, driven_width = 2 : i64}>
