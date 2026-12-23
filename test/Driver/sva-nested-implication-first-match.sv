// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.12.7: the consequent is evaluated separately for each
// match of the antecedent, so a first_match (16.9.8) in a nested antecedent
// selects among the matches of its own evaluation only. The attempt at time 5
// has two outer matches, and only the second one fails the inner implication.
module sva_nested_implication_first_match;
  bit clk;
  bit a = 1, b = 1, c = 1, d = 0;
  int simple_fails, ranged_fails, followed_passes;
  always #5 clk = ~clk;

  simple: assert property (@(posedge clk)
      b[*1:2] |=> (first_match(a) |-> c))
    else simple_fails++;
  ranged: assert property (@(posedge clk)
      b[*1:2] |=> (first_match(a ##[0:1] d) |-> c))
    else ranged_fails++;
  followed: assert property (@(posedge clk)
      b[*1:2] #=# (first_match(a) #-# !c))
    followed_passes++;
    else;

  initial begin
    #11 d = 1;
    #10 b = 0;
    c = 0;
    @(posedge clk);
    #1 $display("%0d %0d %0d", simple_fails, ranged_fails, followed_passes);
    $finish(0);
  end
endmodule

// The attempts at times 5 and 15 both end at time 25.
// CHECK: 2 2 2
