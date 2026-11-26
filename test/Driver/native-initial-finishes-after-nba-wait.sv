// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t 2> %t.timing
// RUN: FileCheck %s --check-prefix=PLAN < %t.timing
// RUN: %t | FileCheck %s

// IEEE 1800-2023 9.2.1: an initial procedure executes once. q changes in the
// NBA region, so an initial signal waiter that reads state stays a runtime
// process to keep Active ordering (the counting procedure). The first
// procedure reads only its own live bit, which no other process, VPI or dump
// accesses, so it stays a generated eval body. Later changes of q must not
// set x again after the last procedure clears it.
// PLAN-NOT: withheld actor: {{.*}}native-initial-finishes-after-nba-wait.sv":[[# @LINE + 12]]:3)
// PLAN: withheld actor: {{.*}}native-initial-finishes-after-nba-wait.sv":[[# @LINE + 15]]:3) reason=initial signal waiter requires Active ordering
// PLAN-NOT: withheld actor: {{.*}}native-initial-finishes-after-nba-wait.sv":[[# @LINE + 10]]:3)
// CHECK: q=5 x=0 count=1

module native_initial_finishes_after_nba_wait;
  logic clk = 0;
  logic [7:0] q = 0;
  logic x = 0;
  int count = 0;
  always #5 clk = ~clk;
  always_ff @(posedge clk) q <= q + 8'd1;
  initial begin
    @(q);
    x = 1;
  end
  initial begin
    @(q);
    count = count + 1;
  end
  initial begin
    #22 x = 0;
    #30 $display("q=%0d x=%b count=%0d", q, x, count);
    $finish;
  end
endmodule
