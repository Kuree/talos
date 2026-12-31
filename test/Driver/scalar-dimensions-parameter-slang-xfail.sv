// XFAIL: *
// RUN: %talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 6.22.2, 20.7: a scalar is equivalent to a simple bit vector
// of one bit, so $dimensions gives 1. Slang gives 0, which fixes the value of a
// parameter.
module top;
  localparam int count = $dimensions(logic);
  initial $display("count=%0d", count);
endmodule

// CHECK: count=1
