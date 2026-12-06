// XFAIL: *
// IEEE 1800-2023 16.14.1 (lrm-2023.txt:31109–31110) permits immediate assertions in concurrent assertion actions.
// Slang v12.2 reports that the immediate assertion must be in a procedural context.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  bit clk, a;
  assert property (@(posedge clk) a)
    assert (a);
endmodule
