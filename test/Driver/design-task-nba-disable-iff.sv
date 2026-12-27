// RUN: talos -O0 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// The condition of a disable iff is evaluated at each change of the reset.
// No <= writes the reset, so the condition can't see the order of the
// updates, and the fork's <= leaves the registers their batch at every
// edge (IEEE 1800-2023 4.6(b), 10.4.2, 16.12).
// CHECK-DAG: end 40 40 37 0
// CHECK-DAG: aot_nba_batches=40
module dut(input logic clk, input logic rst_n, output int count);
  int r[16];
  int failed;
  for (genvar i = 0; i < 16; ++i) begin : lane
    always_ff @(posedge clk) r[i] <= r[i] + (i + 1);
  end
  always_ff @(posedge clk)
    if (!rst_n) count <= 0;
    else count <= count + 1;
  assert property (@(posedge clk) disable iff (!rst_n) 1 |=> count != 0)
  else ++failed;
endmodule
module top;
  logic clk = 0, rst_n = 0;
  int ticks, count;
  dut d(clk, rst_n, count);
  always #5 clk = ~clk;
  initial #32 rst_n = 1;
  initial fork
    forever @(posedge clk) ticks <= ticks + 1;
  join_none
  initial #400 begin
    $display("end %0d %0d %0d %0d", ticks, d.r[0], count, d.failed);
    $finish(0);
  end
endmodule
