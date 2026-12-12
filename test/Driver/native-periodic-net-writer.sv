// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: %t +stop=36 | FileCheck %s

// Keep the Inactive cut after startup so the exclusive loop must check
// its generated net writes against the live Observed subscription.
// The enable changes while clk is low. The continuous assignment produces
// rising edges at 15 and 35 (IEEE 1800-2023 4.9.1 and 9.4.2,
// lrm-2023.txt:3894-3901, 14750-14760).
module top;
  bit clk, en;
  int count, hits, stop;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) en <= !en;
  wire gated = clk & en;
  assert property (@(posedge gated) count >= 0) hits++;

  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 36;
    #(stop);
    #0 $finish(0);
  end
  final $display("count=%0d hits=%0d", count, hits);
endmodule

// CHECK: count=4 hits=2
