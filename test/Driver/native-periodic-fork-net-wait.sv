// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// The runtime owns the waits of the forked processes, so it also runs each
// drive of the nets that they watch, at a checkpoint of the clock loop, and
// wakes every waiter (IEEE 1800-2023 9.4.2, lrm-2023.txt:14750). Neither the
// one-shot wait nor the wait that never ends takes the loop away or makes it
// drain the calendar in every slot. The assertion watches the same net and
// counts each of its rising edges, at 15, 35, 55 and 75. The Inactive cut at
// the end keeps the loop exclusive.
module top;
  bit clk, en, cold;
  int count, hits, checks;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) en <= !en;
  wire gated = clk & en;
  wire never = cold & en;
  initial fork
    begin @(posedge gated); hits++; end
    begin @(posedge never); hits += 100; end
  join_none
  assert property (@(posedge gated) count >= 0) checks++;
  initial begin
    #86;
    #0 $finish(0);
  end
  final $display("count=%0d hits=%0d checks=%0d", count, hits, checks);
endmodule

// CHECK: count=9 hits=1 checks=4
// DIAG: periodic_preparations={{[1-9][0-9]*}} periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}
