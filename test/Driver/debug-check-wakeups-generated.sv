// RUN: %talos -O2 --vpi=off --debug-check-wakeups -emit-llvm %s -o - | FileCheck %s --check-prefix=CODE
// RUN: %talos -O2 --vpi=off --debug-check-wakeups %s -o %t && %t | FileCheck %s
// RUN: %talos -O2 --vpi=off --debug-check-wakeups -DSHARED %s -o %t.shared && %t.shared | FileCheck %s

// Generated code runs these processes without the runtime. Under
// --debug-check-wakeups it reports each one that waits again, so that the
// check at the end of every slot compares the watched values with those of the
// last run (IEEE 1800-2023 9.4.2): without the reports it would stop here.
// CODE: call void @talos_rt_v1_context_note_generated_sleep(
module debug_check_wakeups_generated;
  bit clk = 0;
  logic [7:0] a = 0, b, c, q = 0;
  int falls = 0, edges = 0, cycle = 0;
  always #5 clk = ~clk;
  always_comb b = a ^ 8'h5a;
  always @(b) c = b * 3;
  always_ff @(posedge clk) a <= a + 3;
  always_ff @(posedge clk) q <= q + c;
  always @(negedge clk) falls = falls + a[1:0];
  always @(edge clk) edges = edges + 1;
`ifdef SHARED
  // A delay keeps the calendar shared with the runtime.
  initial forever #7 falls = falls + 0;
`endif
  always_ff @(posedge clk) begin
    cycle <= cycle + 1;
    if (cycle == 40) begin
      $display("%h %h %h %h %0d %0d", a, b, c, q, falls, edges / 2);
      $finish;
    end
  end
  // CHECK: 78 22 66 5c 60 40
endmodule
