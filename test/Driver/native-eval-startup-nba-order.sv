// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t 2> %t.timing
// RUN: FileCheck %s --check-prefix=TIER < %t.timing
// RUN: %t | FileCheck %s

// The initial block's NBA runs in its first activation, before any
// suspension, so it executes before the eval coordinator first runs and does
// not keep the wide root's generated queue open (IEEE 1800-2023 9.2, 9.2.1, 4.5).
// The posedge from `#0 clk = 1` makes the clocked owner stage two more
// updates of `r` in the same time-zero NBA region, after the initial's in
// execution order. 4.6(b) performs all three in that order: the runtime
// barrier commits `a` before the coordinator commits `b` and `c`.
// TIER: talos NBA startup origins: origins=1 roots=1
// TIER-NOT: checkpoint admission
// TIER: talos eval owner:
// CHECK: r=000000000000000b000000000000000c
module native_eval_startup_nba_order;
  logic clk = 1'b0;
  logic [127:0] r;
  initial begin
    r <= {64'h0, 64'ha};
    #0 clk = 1'b1;
  end
  always @(posedge clk) begin
    r <= {64'hb, 64'h0};
    r[3:0] <= 4'hc;
  end
  initial begin
    #1;
    $display("r=%h", r);
    $finish;
  end
endmodule
