// RUN: talos -O3 --vpi=off --debug-check-wakeups %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 14.11: the clocking event is the change of a register that a
// forked process writes in the time step in which `tick` changes. The process
// that `tick` resumes finds the event, and `##0` goes on at once.
module top;
  bit clk, tick, q;
  always #5 clk = ~clk;
  always @(posedge clk) tick <= ~tick;
  default clocking cb @(q);
  endclocking
  initial
    fork
      #15 q <= 1;
    join_none
  // CHECK: block 15 1
  initial begin
    #6;
    @(tick);
    ##0;
    $display("block %0t %b", $time, q);
  end
  initial begin
    #25 q = 0;
    #16 $finish;
  end
endmodule
