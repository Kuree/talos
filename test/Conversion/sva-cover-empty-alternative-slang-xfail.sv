// XFAIL: *
// IEEE 1800-2023 16.12.22 and 16.14.3 permit a cover sequence that also has an empty alternative.
// Slang v12.2 reports that the sequence must not admit an empty match.
// RUN: talos --std=1800-2023 -emit-talos %s -o %t

module top;
  bit clk, q;
  cover sequence (@(posedge clk) q[*]);
endmodule
