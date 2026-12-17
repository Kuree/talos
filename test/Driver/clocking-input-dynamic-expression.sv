// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.13: a clocking input samples its expression with the
// default #1step skew, in the Preponed region, also when it reads a dynamic
// array (16.5.1): the sample holds the elements as they are then, after
// in-place changes and whole assignments, and not a change made at the clock
// edge itself.

module top;
  int x;
  int q[$] = '{0, 0};
  int r[$] = '{0};
  bit clk;
  always #5 clk = ~clk;
  clocking cb @(posedge clk);
    input sx = x + 1;
    input sq = q.sum();
    input sm = x + r.sum() * 10;
  endclocking
  initial begin
    #1 x = 1; q[0] = 1; r.push_back(2);
    @(cb) $display("%0t sx=%0d sq=%0d sm=%0d", $time, cb.sx, cb.sq, cb.sm);
    x = 2; q = '{2, 0}; r[0] = 3;
    @(cb) $display("%0t sx=%0d sq=%0d sm=%0d", $time, cb.sx, cb.sq, cb.sm);
    @(cb) $display("%0t sq=%0d", $time, cb.sq);
    @(cb) $display("%0t sq=%0d", $time, cb.sq);
    $finish;
  end
  initial begin
    repeat (3) @(posedge clk);
    q[1] = 5;
  end
endmodule

// CHECK: 5 sx=2 sq=1 sm=21
// CHECK-NEXT: 15 sx=3 sq=2 sm=52
// CHECK-NEXT: 25 sq=2
// CHECK-NEXT: 35 sq=7
