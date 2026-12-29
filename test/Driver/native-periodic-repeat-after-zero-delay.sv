// RUN: %talos -O3 %s -o %t && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s --check-prefix=DIAG
// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 --two-state --debug-check-wakeups %s -o %t.2s && %t.2s | FileCheck %s
// RUN: %talos -O3 --vpi=read %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// An explicit #0 moves the process to Inactive before the NBA region, so the
// intra-assignment repeat event control captures the pre-NBA value of n and
// waits for two rising edges of c (IEEE 1800-2023 4.4.2.3, 4.4.2.4, 9.4.5).
// The exclusive periodic clock loop must drain that wait instead of stranding
// it, and resume the compiled loop afterwards.
// CHECK: 46 2 5
// DIAG: 46 2 5
// DIAG: aot_fallbacks=0
// DIAG-SAME: periodic_preparations=2
module top;
  bit c;
  int n, x, d = 25;
  always #5 c = !c;
  always @(posedge c) n <= n + 1;
  int r[4];
  for (genvar i = 0; i < 4; ++i)
    always_ff @(posedge c) r[i] <= r[i] + i;
  initial begin
    void'($value$plusargs("t=%d", d));
    #d;
    #0;
    x = repeat (2) @(posedge c) n;
    #1 $display("%0d %0d %0d", $time, x, n);
    $finish;
  end
  initial begin
    #86 $display("missed %0d %0d", x, n);
    $finish;
  end
endmodule
