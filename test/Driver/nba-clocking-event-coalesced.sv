// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.11: `##0` goes on at once if the clocking event has already
// occurred in the time step. The event is a change of a 512-bit register, which
// no process waits for. A process that `tick` resumes finds the event, as both
// updates come in the same NBA region (4.4.2.4).
module top;
  bit clk, tick, rst;
  bit [511:0] q;
  initial begin
    #2 rst = 1;
    #2 rst = 0;
  end
  always #5 clk = ~clk;
  always @(posedge clk) tick <= ~tick;
  always @(posedge clk or posedge rst) q <= rst ? 0 : q + 1;
  default clocking cb @(q);
  endclocking
  initial
    fork
      #10;
    join_none
  // CHECK: block 15 2
  initial begin
    #6;
    @(tick);
    ##0;
    $display("block %0t %0d", $time, q);
  end
  initial #41 $finish;
endmodule
