// XFAIL: *
// IEEE 1800-2023 9.2.2.1 and 20.2: $finish exits simulation on the first iteration.
// Slang 12.2.0+0 reports that the always procedure creates a simulation deadlock.
// RUN: talos --std=1800-2023 -emit-talos %s -o %t

module top;
  always $finish;
endmodule
