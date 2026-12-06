// XFAIL: *
// IEEE 1800-2023 D.2 (lrm-2023.txt:79719–79728): $countdrivers accepts a bit-select of a vector net.
// Slang 12.2.0+0 rejects the bit-select with "expected a reference to a net".
// RUN: talos --std=1800-2023 -emit-slang %s -o %t

module top;
  wire [1:0] bus;
  initial if ($countdrivers(bus[0])) $display("contention");
endmodule
