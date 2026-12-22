// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Two drives that one statement makes and that mature at the same clocking
// event take effect in the order they were made, so the last value is driven
// (IEEE 1800-2023 14.16, 14.16.2).
module top;
  bit clk;
  logic [7:0] n;
  logic [7:0] z = 1;
  always #5 clk = !clk;
  clocking cb @(posedge clk);
    output n;
  endclocking
  always @(n) $display("%0t n=%0d", $time, n);
  initial begin
    // CHECK: 5 n=2
    // CHECK-NEXT: 15 n=3
    // CHECK-NEXT: 25 n=4
    repeat (4) begin
      cb.n <= z;
      @(cb);
      z = z + 1;
    end
    #10 $finish(0);
  end
endmodule
