// XFAIL: *
// RUN: %talos -emit-slang %s -o /dev/null

// IEEE 1800-2023 A.6.5: an event_expression is an expression with an optional
// iff, and the expression may start with a parenthesis. Slang v12.2 reports
// "expected ')'" at iff.
module top(input logic a, b, c);
  always @((a & b) iff c) $display("changed");
endmodule
