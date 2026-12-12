// RUN: talos -O1 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// A clocking block event in the design does not replace the wakes of the
// other compiled processes: each edge of a net that the runtime resolves
// still runs the processes that wait for it (IEEE 1800-2023 9.4.2, 14.10).
module top;
  bit clk, d, en = 1;
  int cycles, rises, falls, changes, blocks;
  wire a = d;
  wire w;
  pullup (w);
  tranif1 (a, w, en);

  always #5 clk = !clk;
  always @(posedge clk) begin
    cycles <= cycles + 1;
    d <= !d;
  end
  // The switch moves between data changes, so every edge of w is one change.
  always @(negedge clk) en <= cycles % 4 != 1;
  // The order in which the net's first drivers settle at time 0 is free.
  always @(posedge w) if ($time > 0) rises <= rises + 1;
  always @(negedge w) if ($time > 0) falls <= falls + 1;
  always @(w) if ($time > 0) changes <= changes + 1;

  clocking cb @(posedge clk);
    input cycles;
  endclocking
  always @(cb) blocks <= blocks + 1;

  initial #102 $finish(0);
  // CHECK: cycles=10 blocks=10 w=0 rises=5 falls=5 changes=10
  final
    $display("cycles=%0d blocks=%0d w=%b rises=%0d falls=%0d changes=%0d",
             cycles, blocks, w, rises, falls, changes);
endmodule
