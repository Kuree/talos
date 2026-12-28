// RUN: talos -O3 --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s

// The #0 reader still sees q before the edge's NBA (4.4.2.3, 4.4.2.4).
// The conditional wait requires the runtime scheduler. Its queue owns the
// startup captures, so no static NBA plan is needed for the guarded kernel.
// PLAN: talos clocked kernel: {{.*}} gated=1
// PLAN: static fanout disabled: runtime watch needs conditional scheduling
// PLAN-NOT: talos native unchanged NBA roots
// PLAN: talos native table processes:
// CHECK: 4 12
module top;
  bit clk;
  int i, q, sample;
  always #5 clk = !clk;
  always @(posedge clk) i <= i + 1;
  always @(posedge clk) if (i >= 2) q <= q + 2;

  initial begin
    automatic int k = 2;
    @(posedge clk iff i > k);
    @(posedge clk);
    #0;
    sample = q;
  end
  initial begin
    repeat (8) @(negedge clk);
    $display("%0d %0d", sample, q);
    $finish(0);
  end
endmodule
