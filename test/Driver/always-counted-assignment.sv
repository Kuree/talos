// RUN: %talos -O3 --vpi=off --native-scheduler=eval --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: %talos -O3 --two-state --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s

// A blocking assignment holds the process for two falling edges. The
// nonblocking assignment starts a new count every rising edge. Both
// capture the old value of n (IEEE 1800-2023 9.4.5, 10.4.2).
// PLAN-NOT: no fast clock loop
// CHECK: n=10 blocking=8 queued=8
module always_counted_assignment;
  bit clk;
  int n, blocking, queued;
  int data[8];
  always #5 clk = ~clk;
  always @(posedge clk) n <= n + 1;
  for (genvar i = 0; i < 8; ++i)
    always @(posedge clk) data[i] <= data[i] + n + i;
  always @(posedge clk) blocking = repeat (2) @(negedge clk) n;
  always @(posedge clk) queued <= repeat (2) @(negedge clk) n;
  initial begin
    #102 $display("n=%0d blocking=%0d queued=%0d", n, blocking, queued);
    $finish;
  end
endmodule
