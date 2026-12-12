// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t +stop=36 > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// The assertions wait in every cycle for a net and for a variable that a gate
// derives from the clock (IEEE 1800-2023 9.4.2, lrm-2023.txt:14750). The
// clock loop then shares the calendar from the first edge: the check for live
// waits would keep an exclusive loop out for the whole run.
module top;
  bit clk, en, stored;
  int count, hits, checks, stop;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) en <= !en;
  wire gated = clk & en;
  always_comb stored = clk & !en;
  assert property (@(posedge gated) count >= 0) hits++;
  assert property (@(posedge stored) count >= 0) checks++;
  initial begin
    if (!$value$plusargs("stop=%d", stop)) stop = 36;
    #(stop) $finish(0);
  end
  final $display("count=%0d hits=%0d checks=%0d", count, hits, checks);
endmodule

// CHECK: count=4 hits=2 checks=2
// DIAG: periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains={{[1-9][0-9]*}}
