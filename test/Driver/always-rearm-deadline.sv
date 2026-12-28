// RUN: %talos -O3 --vpi=off --native-scheduler=eval --explain-scheduler %s -o %t 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen > %t.ref
// RUN: %t | diff -u %t.ref -
// RUN: %talos -O3 --vpi=off --native-scheduler=eval -DLATE_CLOCK %s -o %t.late
// RUN: %talos -O3 --native-scheduler=generic -DLATE_CLOCK %s -o %t.late.gen && %t.late.gen > %t.late.ref
// RUN: %t.late | diff -u %t.ref -
// RUN: %talos -O3 --execution-tier=native --vpi=off -DLATE_CLOCK %s -o %t.auto && %t.auto | diff -u %t.late.ref -

// A return from the delay can rearm the outer control in time to catch
// the edge only if it runs first in Active (IEEE 1800-2023 4.5, 4.7,
// 9.2.2.1, 9.4.2). The shared loop takes the clock first in both source
// orders. Auto keeps the runtime order for this small design, including
// across the force and release.
// PLAN-NOT: no fast clock loop
module always_rearm_deadline;
  bit clk;
  int edges, entries, returns;
  int delay = 10;
  int data[8];
`ifndef LATE_CLOCK
  always #5 clk = ~clk;
`endif
  always @(posedge clk) edges <= edges + 1;
  for (genvar i = 0; i < 8; ++i)
    always @(posedge clk) data[i] <= data[i] + edges + i;
  always @(posedge clk) begin
    entries++;
    #delay;
    returns++;
    $display("t=%0t clk=%b edges=%0d", $time, clk, edges);
  end
`ifdef LATE_CLOCK
  always #5 clk = ~clk;
`endif
  initial begin
    #42 force clk = 0;
    #17 release clk;
    #63 $display("%0d %0d %0d", edges, entries, returns);
    $finish;
  end
endmodule
