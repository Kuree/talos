// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 22.6: a macro condition in parentheses may be followed
// directly by another directive. Slang v12.2 reports a missing `endif.
`define A
`ifdef (A)
`define R 1
`endif
module top;
  initial $display(`R);
endmodule
