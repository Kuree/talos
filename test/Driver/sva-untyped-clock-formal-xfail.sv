// XFAIL: *
// RUN: talos --std=1800-2023 -emit-talos %s -o /dev/null

// IEEE 1800-2023 16.8 permits an event expression as an untyped sequence
// argument (lrm-2023.txt:26118–26136).
// Slang v12.2 emits no diagnostic and builds InvalidAssertionExpr for the
// expansion. Talos's frontend reports the invalid semantic AST node.
module sva_untyped_clock_formal_xfail;
  logic clk0, clk1, value;

  sequence sampled(clock_formal);
    @(clock_formal) value;
  endsequence

  assert property (sampled(posedge clk0 or negedge clk1));
endmodule
