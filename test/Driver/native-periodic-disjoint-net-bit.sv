// RUN: talos -O3 --two-state --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// Compiled code writes bits 1 and 5 of the net and bit 2 of the variable.
// The waits watch other bits of both, also between the written ones. An event
// control is sensitive only to the bits of its expression (IEEE 1800-2023
// 9.4.2, lrm-2023.txt:14750), so no wait needs a compiled write and the clock
// loop runs from the first edge to the end, also behind the Inactive cut.
module top;
  bit clk, en;
  wire [5:0] net;
  bit [3:0] store;
  int count, hits;
  always #5 clk = !clk;
  always @(posedge clk) count <= count + 1;
  always @(negedge clk) en <= !en;
  assign net[1] = clk & en;
  assign net[5] = clk & !en;
  always_comb store[2] = clk & en;
  initial repeat (3) begin @(posedge net[3]); hits++; end
  initial begin @(store[1:0]); hits++; end
  assert property (@(posedge net[2]) count >= 0) else hits++;
  initial begin
    #86;
    #0 $finish(0);
  end
  final $display("count=%0d hits=%0d", count, hits);
endmodule

// CHECK: count=9 hits=0
// DIAG: periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}
