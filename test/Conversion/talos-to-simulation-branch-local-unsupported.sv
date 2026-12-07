// RUN: not talos --std=1800-2023 -emit-sim -DTEST_AND %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=AND
// RUN: not talos --std=1800-2023 -emit-sim %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=CALL

// IEEE 1800-2023 16.10 and 16.11 (lrm-2023.txt:28499–28506,
// 28532–28539) describe distinct local flow and match-item rules.
module top;
  bit clk, left, right;
  int data;
`ifdef TEST_AND
  property p;
    int x, y;
    @(posedge clk) ((left, x = data) and (right, y = data)) |=> x == y;
  endproperty
`else
  property p;
    int saved;
    @(posedge clk)
      ((left, saved = data, $display("left")) or (right, saved = data))
        |=> saved == data;
  endproperty
`endif
  assert property (p);
endmodule

// AND: error: SVA property operator 'and' is not executable yet
// CALL: error: branch-local implication does not support match-item subroutine calls
