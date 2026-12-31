// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// Dimension 2 is the fixed size of int (20.7). Querying it never
// reads the dynamic array or samples the clocking variable (16.5.1).
module top;
  bit clk;
  int rows[2][];
  clocking cb @(posedge clk);
    input #0 row = rows[1];
  endclocking
  initial #1 $display("%0d", $sampled($size(cb.row, 2)));
endmodule

// CHECK: 32
