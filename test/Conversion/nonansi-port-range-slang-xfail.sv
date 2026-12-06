// XFAIL: *
// IEEE 1800-2023 23.2.2.1 (lrm-2023.txt:48117–48119): a non-ANSI port and its separate vector declaration must have identical ranges.
// Slang 12.2.0+0 accepts this scalar port with a conflicting vector range.
// RUN: not talos --std=1800-2023 -emit-slang %s -o %t

module top(result);
  output result;
  reg [7:0] result;
endmodule
