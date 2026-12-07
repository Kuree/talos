// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines --implicit-check-not=completion=
// RUN: not talos --std=1800-2023 --vpi=off -DSTRONG_OPERAND -emit-sim %s -o %t.strong 2>&1 | FileCheck %s --check-prefix=STRONG

// IEEE 1800-2023 16.12.2 (lrm-2023.txt:28846–28856) requires a match for a
// strong operand. Both weak operands can still succeed at shutdown when
// neither destination clock occurs again (16.13.2, 30456–30469).
module top;
  bit source, left_clk, right_clk;
  int passes, failures;
  bit ending;

  assert property (@(posedge source) 1'b1 |=>
    (@(posedge left_clk) 1'b1) and
`ifdef STRONG_OPERAND
    strong(@(posedge right_clk) 1'b1)
`else
    (@(posedge right_clk) 1'b1)
`endif
  ) begin
    passes++;
    if (ending)
      $display("completion=%0d,%0d", passes, failures);
  end else begin
    failures++;
    if (ending)
      $display("completion=%0d,%0d", passes, failures);
  end

  initial begin
    #1 source = 1;
    #1 left_clk = 1; right_clk = 1;
    #1 source = 0;
    #1 source = 1;
    #1 $display("before=%0d,%0d", passes, failures);
    ending = 1;
    $finish;
  end
endmodule

// CHECK: before=1,0
// CHECK-NEXT: completion=2,0
// STRONG: error: SVA 'strong' end-of-simulation qualification currently requires one outermost bounded sequence property
