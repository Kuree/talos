// REQUIRES: native-elf
// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// Each trigger wakes five listeners (15.5.1). The listeners that have
// returned to @e stay out of the poll set for the rest of the clock cycle.
// Allow for startup, the clock, the sampler and one selection per wake.
// CHECK: 10 50 0
// CHECK: talos-signal-diagnostics
// CHECK-SAME: readiness_calls={{[0-9]{1,2}|1[0-9][0-9]}} candidate_scans={{[0-9]{1,2}|[12][0-9][0-9]}} scheduler_iterations=
// CHECK-SAME: candidate_inventory_visits={{[0-9]{1,2}|1[0-9][0-9]}} periodic_quiet_edges=

module top;
  bit c;
  int q, z[5], y[5], cycles = 10;
  always #5 c = !c;
  always @(posedge c) q <= q + 1;
  event e;
  always @(posedge c) -> e;
  for (genvar i = 0; i < 5; i++) begin
    initial forever begin
      @e;
      z[i]++;
    end
  end
  initial begin
    void'($value$plusargs("n=%d", cycles));
    repeat (cycles) @(negedge c);
    #1 $display("%0d %0d %0d", q, z.sum(), y.sum());
    $finish(0);
  end
endmodule
