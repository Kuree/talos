// RUN: talos -O3 --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=MERGE < %t.log
// RUN: %t | FileCheck %s
// RUN: talos -O3 --two-state --mlir-timing %s -o %t.two 2> %t.two.log
// RUN: FileCheck %s --check-prefix=MERGE < %t.two.log
// RUN: %t.two | FileCheck %s

// Each bank has its own enable. A high group reset must still cancel the
// attempt, even when the reset drops in the next Active iteration (16.12).
// MERGE: talos coalesce-drivers: candidates=4 merged=4
// CHECK: 0 0000
module top;
  bit clk, request, armed = 1;
  bit [3:0] enable = '1;
  wire [3:0] reset;
  int failures;
  for (genvar i = 0; i < 4; i++)
    assign reset[i] = request & enable[i];
  always #5 clk = !clk;
  assert property (@(posedge clk) disable iff (armed && (&reset)) 1 |=> 0)
    else failures++;
  initial begin
    #8 request = 1;
    #0 request = 0;
    #9 $display("%0d %b", failures, reset);
    $finish(0);
  end
endmodule
