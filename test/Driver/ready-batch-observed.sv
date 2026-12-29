// REQUIRES: native-elf
// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// The queue write sends each rising edge to the runtime. Keep the
// assertion wake for Observed instead of selecting it both before and
// after the coordinator runs (4.5). Exactly seven samples have n+i == 6.
// CHECK: 100 7
// CHECK: talos-signal-diagnostics
// CHECK-SAME: candidate_scans={{[0-9]{1,2}|1[0-4][0-9]}} scheduler_iterations=
// CHECK-SAME: aot_checkpoints=100

module leaf(input bit clk, input int n, output int failed);
  assert property (@(posedge clk) n != 6) else failed++;
endmodule

module top;
  bit clk;
  int n, a[$], failed[8];
  always #5 clk = !clk;
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) a.push_back(n);
  for (genvar i = 0; i < 8; ++i)
    leaf l(clk, n + i, failed[i]);
  initial #1001 begin
    $display("%0d %0d", a.size(), failed.sum());
    $finish(0);
  end
endmodule
