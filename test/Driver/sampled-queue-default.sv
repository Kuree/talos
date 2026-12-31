// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s

// The first clock tick returns the same value as the default sample.
// No sensitivity to the history's internal validity bit (16.9.3, 9.4.2).
module top;
  bit c;
  int q[$] = {4, 5};
  int y, n;
  default clocking cb @(posedge c); endclocking
  always_comb begin
    y = $past(q[0]);
    n++;
  end
  initial begin
    #1 q = {4, 5};
    #1 c = 1;
    #1 c = 0;
    #1 $display("%0d %0d", n, y);
  end
endmodule

// CHECK: 1 4
