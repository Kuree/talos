// REQUIRES: native-elf
// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// Ten edges wake four listeners and a counter (4.5). Select the first
// member from the same walk that orders the other four. The clock and
// the sampler need no walk through the sleeping listeners.
// CHECK: 10 40 0
// CHECK: talos-signal-diagnostics
// CHECK-SAME: candidate_inventory_visits={{[0-9]|[1-7][0-9]}} periodic_quiet_edges=

module top;
  bit c;
  int q, z[4], y[4], cycles = 10;
  always #5 c = !c;
  always @(posedge c) q <= q + 1;
  for (genvar i = 0; i < 4; i++) begin
    initial forever begin
      @(posedge c);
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
