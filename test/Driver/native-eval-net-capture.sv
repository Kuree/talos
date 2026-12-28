// RUN: talos -O3 --native-scheduler=eval --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe | FileCheck %s

// The force only affects req (IEEE 1800-2023 10.6.2). The driver stays
// direct. The out-of-line function reads the wire before the NBA updates
// n (4.9.1, 10.4.2). At the eighth edge w is 28, with three set bits.
// PLAN: reason=runtime-state-access operation=simulation.net.read
// PLAN: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=1
// CHECK: 8 3
module top;
  bit clk, req;
  int n, q;
  wire [31:0] w = n*3+7;
  function automatic int readback;
    return w[0] + w[1] + w[2] + w[3]
         + w[4] + w[5] + w[6] + w[7]
         + w[8] + w[9] + w[10] + w[11]
         + w[12] + w[13] + w[14] + w[15];
  endfunction
  always #5 clk = !clk;
  always @(posedge clk) begin n <= n+1; q <= readback(); end
  initial begin
    #2 force req=1;
    #19 release req;
    #58 $display("%0d %0d",n,q);
    $finish(0);
  end
endmodule
