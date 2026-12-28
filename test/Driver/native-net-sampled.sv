// RUN: talos -O3 --native-scheduler=eval %s -o %t && %t | FileCheck %s --check-prefix=NOW
// RUN: talos -O0 -DHISTORY %s -o %t && %t | FileCheck %s --check-prefix=PAST

// At 55 the net is 6. The Preponed value of n is 5 and the previous
// odd sample was 3 (IEEE 1800-2023 4.9.1, 10.4.2, 16.5.1, 16.9.3).
// NOW: 11
// PAST: 9
module top;
  bit clk, flag;
  int n, q;
  wire [31:0] w = n + 1;
  always #5 clk = !clk;
  always @(posedge clk) n <= n + 1;
`ifdef HISTORY
  always @(posedge clk) q <= w + (n > 2 ? $past(n, 1, n[0]) : 0);
`else
  always @(posedge clk) q <= w + (n > 2 ? $sampled(n) : 0);
`endif
  initial begin
    #1 force flag = 1;
    #11 release flag;
    #46 $display("%0d", q);
    $finish(0);
  end
endmodule
