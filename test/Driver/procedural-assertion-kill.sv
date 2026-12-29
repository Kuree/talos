// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 16.14.6, 20.11. The kill at 17 ends the live attempt
// from 15. The kill at 25 flushes the new instance before Observed.
// Re-enabling allows new attempts. Off preserves an already queued one.
// CHECK: failures 2 preserved 1
module top;
  bit clk, a = 1, b;
  int failures, preserved;
  always #5 clk = !clk;
  always @(posedge clk) begin
    check_next: assert property (a |=> b) else failures++;
    if ($time == 25) begin
      $assertkill(0, check_next);
      $asserton(0, check_next);
    end
    check_off: assert property (a |=> b) else preserved++;
    $assertoff(0, check_off);
  end
  initial begin
    #17 $assertkill(0, check_next);
    #2 $asserton(0, check_next);
    #28 $display("failures %0d preserved %0d", failures, preserved);
    $finish(0);
  end
endmodule
