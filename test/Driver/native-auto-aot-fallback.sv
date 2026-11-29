// RUN: talos --mlir-timing %s -o %t 2> %t.timing
// RUN: FileCheck %s --check-prefix=PLAN < %t.timing
// RUN: %t | FileCheck %s

// A plan that may become an eval plan keeps on the runtime what an eval plan
// cannot own: here an always_comb that enables a task, which keeps its own
// activation (IEEE 1800-2023 9.2.2.2.1); the clocked process's $fatal task
// becomes a function copy its caller polls after (20.10). When that leaves no
// profitable plan, auto declines the eval plan and takes the AOT admission,
// which keeps those processes native and schedules the whole design, before
// the generic scheduler.
// PLAN: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=0
// PLAN: talos native eligibility without eval plan: fully_eligible=1
// CHECK: n=5 m=6
module top;
  logic clk = 0;
  int n = 0, m = 0;
  task automatic check(int v);
    if (v > 100) $fatal(1, "too big %0d", v);
  endtask
  task automatic bump(inout int x);
    x = x + 1;
  endtask
  always @(posedge clk) begin
    check(n);
    n <= n + 1;
  end
  always_comb begin
    m = n;
    bump(m);
  end
  initial begin
    repeat (10) #1 clk = ~clk;
    $display("n=%0d m=%0d", n, m);
    $finish;
  end
endmodule
