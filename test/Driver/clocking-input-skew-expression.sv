// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.4, 14.13: a clocking input with an input skew of a delay
// samples its expression that much before the clocking event, also when the
// expression reads a dynamic array whose elements change in place.

module top;
  int q[$] = '{0, 0};
  int x;
  bit clk;
  always #5 clk = ~clk;
  clocking cb @(posedge clk);
    input #2 sx = x + 1;
    input #2 sq = q.sum();
  endclocking
  initial begin
    #1 q[0] = 1; x = 1;
    @(cb) $display("%0t sx=%0d sq=%0d", $time, cb.sx, cb.sq);
    q[1] = 2; x = 2;
    @(cb) $display("%0t sx=%0d sq=%0d", $time, cb.sx, cb.sq);
    #9 q = '{5}; x = 5;
    @(cb) $display("%0t sx=%0d sq=%0d", $time, cb.sx, cb.sq);
    @(cb) $display("%0t sx=%0d sq=%0d", $time, cb.sx, cb.sq);
    $finish;
  end
endmodule

// CHECK: 5 sx=2 sq=1
// CHECK-NEXT: 15 sx=3 sq=3
// CHECK-NEXT: 25 sx=3 sq=3
// CHECK-NEXT: 35 sx=6 sq=5
