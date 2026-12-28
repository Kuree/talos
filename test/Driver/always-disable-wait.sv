// RUN: %talos -O3 --vpi=off --native-scheduler=eval --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: %talos -O3 --debug-check-wakeups %s -o %t.check && %t.check | FileCheck %s

// A disable resumes after its named block (IEEE 1800-2023 9.6.2). The
// falling clock edge with n odd disables outer before phase falls. The
// second process still executes the tail of the body when it skips the
// inner block, even with only one event control.
// PLAN-NOT: no fast clock loop
// CHECK: entered=10 completed=5 kept=5 tail=10 data=75
module always_disable_wait;
  bit clk, phase;
  int n, entered, completed, kept, tail;
  int data[8];
  always #5 clk = ~clk;
  always @(posedge clk) begin
    n <= n + 1;
    phase <= !phase;
  end
  for (genvar i = 0; i < 8; ++i)
    always @(negedge clk) data[i] <= data[i] + n + i;

  always @(posedge clk) begin : outer
    entered++;
    @(negedge phase);
    completed++;
  end
  always @(negedge clk) if (n[0]) disable outer;
  always @(posedge clk) begin
    begin : inner
      if (n[0]) disable inner;
      kept++;
    end
    tail++;
  end
  initial begin
    #102 $display("entered=%0d completed=%0d kept=%0d tail=%0d data=%0d",
                  entered, completed, kept, tail, data[2]);
    $finish;
  end
endmodule
