// RUN: talos -O3 --vpi=off --timescale=1ns/1ns %s -o %t.exe
// RUN: %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode --vpi=off --timescale=1ns/1ns %s -o %t.bc.exe
// RUN: %t.bc.exe | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.12: r rises in time step 6, so $sampled(r) is 1
// from the beginning of step 7, where nothing writes r. The attempt of time 5
// is disabled there; the attempt of time 15 fails at 25. An event control of
// the sampled value sees it change in step 7 as well (9.4.2).
module top;
  bit clk, r, other;
  int failed, never;
  always #5 clk = !clk;
  assert property (@(posedge clk) disable iff (r && $sampled(r)) 1'b1 |=> r)
  else failed++;
  assert property (@(posedge clk)
                   disable iff ($sampled(r) && !$sampled(r)) 1'b1 |=> r)
  else never++;
  // CHECK: sampled value rises at 7
  initial begin
    @(posedge $sampled(r));
    $display("sampled value rises at %0t", $time);
  end
  initial begin
    #6 r = 1;
    #1 other = 1;
    #1 r = 0;
    // CHECK-NEXT: failed 1 2
    #21 $display("failed %0d %0d", failed, never);
    $finish(0);
  end
endmodule
