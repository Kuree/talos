// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 4.4.2.3-4 and D.2. The Inactive reader counts one
// driver of 1. The NBA that will make it drive 0 is still pending.
// CHECK: zeros=0 total=1
module top;
  bit clk, tick, data;
  wire line = !data;
  int forced, total, zeros, ones;

  function automatic void count(int depth);
    if (depth) count(depth-1);
    else void'($countdrivers(line, forced, total, zeros, ones));
  endfunction

  always #7 clk = !clk;
  always @(posedge clk) data <= 1;
  always @(posedge clk) tick = !tick;
  always @(tick) #0 count(4);
  initial #9 begin
    $display("zeros=%0d total=%0d", zeros, total);
    $finish(0);
  end
endmodule
