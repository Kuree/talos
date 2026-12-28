// RUN: talos -O3 --native-scheduler=eval --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: %t.exe +count | FileCheck %s

// $test$plusargs reads the command line (IEEE 1800-2023 21.6). Only the
// rising-edge process needs the service.
// PLAN: reason=runtime-state-access operation=simulation.plusarg.test
// PLAN: talos eval executor inventory: tier1=1 tier2=0 runtime_checkpoints=1
// CHECK: 4 4
module top;
  bit clk;
  int x, y;
  always #5 clk = ~clk;
  always @(posedge clk) if ($test$plusargs("count")) x <= x + 1;
  always @(negedge clk) y <= y + 1;
  initial begin
    #41 $display("%0d %0d", x, y);
    $finish(0);
  end
endmodule
