// RUN: not talos --std=1800-2023 -emit-llvm %s 2>&1 | FileCheck %s

// The history of an expression has a value at every tick of its clock (IEEE
// 1800-2023 16.9.3). An automatic variable does not exist at every tick.
module native_sampled_explicit_clock_negative;
  bit clk;
  int n;
  task automatic show(input int offset);
    $display("%0d", $past(n + offset, 1, , @(posedge clk)));
  endtask
  always @(posedge clk) show(n + 10);
endmodule

// CHECK: error: $past explicit clock outside a procedure clocked by it currently requires whole packed static variable operands
