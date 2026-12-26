// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.11: a process with a start-up delay speaks for a clock loop
// that keeps the assignments to itself. The runtime still has to see the change
// of q, which is the clocking event, or `##0` waits for the next one.
module top;
  bit clk, tick, rst;
  int cyc;
  bit [31:0] q;
  bit [31:0] f[20];
  initial begin
    #2 rst = 1;
    #2 rst = 0;
  end
  always #5 clk = ~clk;
  always @(posedge clk) begin
    tick <= ~tick;
    cyc <= cyc + 1;
  end
  always @(posedge clk) q <= q + 1;
  default clocking cb @(q);
  endclocking
  // CHECK: cycle 5 1
  // CHECK-NEXT: cycle 15 2
  // CHECK-NEXT: cycle 25 3
  // CHECK-NEXT: cycle 35 4
  always @(tick) begin
    ##0;
    $display("cycle %0t %0d", $time, q);
  end
  // The loop needs enough work to be generated.
  for (genvar i = 0; i < 20; i++)
    always @(posedge clk) f[i] <= f[i] + i + cyc;
  initial #43 $finish;
endmodule
