// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// A forked process waits once for a gated clock net. The runtime runs the
// net's drive, which can wake the process (IEEE 1800-2023 9.4.2). It does so
// at each edge, so the clock loop shares its time steps instead of ending at
// every edge, and drains the runtime only where a wait or a delay ends.
module top;
  bit clk, en;
  int count, hits, stop;
  time at;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) en <= !en;
  wire gated = clk & en;
  initial fork
    begin @(posedge gated); hits++; at = $time; end
  join_none
  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 86;
    #(stop) $finish(0);
  end
  final $display("count=%0d hits=%0d at=%0t", count, hits, at);
endmodule

// CHECK: count=9 hits=1 at=15
// DIAG: periodic_preparations={{[1-9][0-9]*}} periodic_clocks_high_water=1 periodic_slot_drains={{[1-9]}}{{$}}
