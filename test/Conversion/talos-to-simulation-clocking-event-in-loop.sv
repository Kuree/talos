// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.10: @(cb) waits for the next clocking block event, which
// 14.13 triggers in the Observed region. Only the first pass through a loop,
// a randsequence repeat or a recursive production after @(posedge clk) is
// sure to come before this time step's event; later passes come after it, so
// the runtime tells whether it is still to come. The same holds for ##0
// (14.11).
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.clocking_block_event.pending posedge

module top;
  bit clk;
  int n;
  clocking cb @(posedge clk); endclocking
  default clocking cb;
  initial begin
    @(posedge clk);
    repeat (3) @(cb);
  end
  initial begin
    @(posedge clk);
    while (n < 3) begin @(cb); n++; end
  end
  initial begin
    @(posedge clk);
    repeat (2) ##0;
  end
  initial begin
    @(posedge clk);
    randsequence (main)
      main : repeat (3) item;
      item : { @(cb); };
    endsequence
  end
  initial begin
    @(posedge clk);
    randsequence (main)
      main : rec;
      rec : { n++; @(cb); } next;
      next : rec := (n < 3 ? 1 : 0) | {} := (n < 3 ? 0 : 1);
    endsequence
  end
endmodule
