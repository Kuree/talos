// RUN: talos -O3 --execution-tier=native --vpi=off %s -o %t
// RUN: %t | FileCheck %s

// Negating X leaves X, so only the other clock has edges (IEEE 1800-2023,
// lrm-2023.txt:6353, 18186-18196, 14782-14784).
module top;
  bit good;
  logic clk;
  int rises, changes;
  always #7 good = ~good;
  always #5 clk = ~clk;
  always @(posedge good) rises <= rises + 1;
  always @(clk) changes++;
  initial begin
    #36 $display("rises=%0d changes=%0d clk=%b", rises, changes, clk);
    $finish(0);
  end
endmodule

// CHECK: rises=3 changes=0 clk=x
