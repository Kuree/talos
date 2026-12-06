// XFAIL: *
// IEEE 1800-2023 9.2.2.1 and 20.2 (lrm-2023.txt:14037–14048,40749): $finish exits simulation on the first iteration.
// Slang 12.2.0+0 reports that the always procedure creates a simulation deadlock.
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  always $finish;
endmodule
