// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.4.2.3, 14.13: the iff condition of a clock is evaluated when
// the edge occurs, before the clocking block updates cb.y at that edge, and all
// of its bits count. y and mask are true from 11 until 21, so the singly
// clocked properties match at 25 (cb.y) and 15 (mask), and the multiclocked
// ones a clock tick later.
module top;
  logic clk = 0, y = 0;
  logic [1:0] mask = 0;
  always #5 clk = ~clk;
  clocking cb @(posedge clk);
    input y;
  endclocking
  initial begin
    #11 y = 1; mask = 2;
    #10 y = 0; mask = 0;
    #30 $finish(0);
  end
  cover property (@(posedge clk iff cb.y) 1) $display("%0t cb one", $time);
  cover property (@(posedge clk iff cb.y) 1 ##1 @(posedge clk) 1)
    $display("%0t cb two", $time);
  cover property (@(posedge clk iff mask) 1) $display("%0t mask one", $time);
  cover property (@(posedge clk iff mask) 1 ##1 @(posedge clk) 1)
    $display("%0t mask two", $time);
endmodule

// CHECK: 15 mask one
// CHECK-NEXT: 25 {{cb one|mask two}}
// CHECK-NEXT: 25 {{cb one|mask two}}
// CHECK-NEXT: 35 cb two
// CHECK-NOT: {{one|two}}
