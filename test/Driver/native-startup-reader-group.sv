// RUN: talos -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s

// A single initial procedure reads every counter. It wakes on the second
// rising edge and runs in Inactive, before the NBAs (4.4.2.3-4). Once it
// returns it cannot read again (9.2.1).
// PLAN: talos clocked kernel: {{.*}} gated=2
// CHECK: 3 12
module top;
  bit clk, pulse;
  int left, right, seen;
  always #5 clk = !clk;
  always @(posedge clk) left <= left + 1;
  always @(posedge clk) right <= right + 2;
  initial #15 pulse = 1;
  initial @(posedge pulse) #0 seen = left + right;
  initial begin
    #40 $display("%0d %0d", seen, left + right);
    $finish(0);
  end
endmodule
