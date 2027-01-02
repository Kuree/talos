// XFAIL: *
// IEEE 1800-2023 6.4 and 10.6.2: a singular variable, including a fixed unpacked array element, may be forced.
// Slang 12.2.0+0 rejects the array element with -Wbad-procedural-force.
// RUN: talos --std=1800-2023 -emit-talos %s -o %t

module top;
  logic values[2];
  initial begin
    force values[0] = 1'b1;
    release values[0];
  end
endmodule
