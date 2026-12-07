// RUN: not talos --std=1800-2023 --vpi=off -emit-sim %s -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 16.12 (lrm-2023.txt:28825–28829) reads the current
// disable condition. The asynchronous observer currently requires
// statically allocated operands.
module top;
  bit clk;
  initial begin
    automatic bit disabled;
    expect (@(posedge clk) disable iff (disabled) 1'b1);
  end
endmodule

// CHECK: error: expect disable cannot observe an automatic variable
