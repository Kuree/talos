// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +stop=36 > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// The runtime monitor watches a different bit of the same packed root.
// Only bit 0 toggles, so the clock loop can own the calendar exclusively.
module top;
  bit [1:0] clocks;
  int count, hits, stop;
  always #5 clocks[0] = !clocks[0];
  always @(posedge clocks[0]) count <= count + 1;
  assert property (@(posedge clocks[1]) count >= 0) hits++;

  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 36;
    #(stop) $finish(0);
  end
  final $display("count=%0d hits=%0d", count, hits);
endmodule

// CHECK: count=4 hits=0
// DIAG: periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}
