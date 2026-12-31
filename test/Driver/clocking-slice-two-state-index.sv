// RUN: talos --two-state -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 11.2.1, 14.15. The comparison selects 0 at elaboration.
// The event captures row = 0 at time 6 and retains Q = 1. The first
// clocking sample with data[0][0][1] high is at time 15.
module top #(parameter logic [1:0] P = 2'b0x) ();
  localparam int Q = 1;
  bit clk, row;
  bit [1:0][1:0][1:0] data;
  int seen;
  clocking cb @(posedge clk);
    input data;
  endclocking
  always #5 clk = !clk;
  initial begin
    #6 @(posedge cb.data[row][P === 2'b00][Q]);
    seen = $time;
  end
  initial begin
    #8 row = 1;
    #2 data[0] = 4'b0111;
    #10 data[0][1][1] = 1;
    #6 $display("seen=%0d", seen);
    $finish;
  end
  // CHECK: seen=15
endmodule
