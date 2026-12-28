// RUN: %talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=BATCHES < %t.diag

// 128 assertions start an attempt at the first clock edge, and each one ends
// the batch of processes that the scheduler has collected. If it collected all
// that remain again after each one, 128 processes would run from 128 batches,
// and the time would grow with the square of their number.
// CHECK: failed=1152
// BATCHES: talos-observed-batch activations={{[0-9][0-9]?$}}
module leaf(input wire clk, input wire rst, output int f);
  bit low;
  assert property (@(posedge clk) disable iff (rst) 1 |=> low) else f++;
endmodule
module top;
  logic clk = 0, low = 0;
  int f[128];
  for (genvar i = 0; i < 128; ++i) begin : g
    leaf l(clk, low, f[i]);
  end
  initial forever #5 clk = !clk;
  initial #102 begin
    $display("failed=%0d", f.sum());
    $finish(0);
  end
endmodule
