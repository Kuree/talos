// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1. A net starts with the sampled default of its
// data type, even when its live, undriven value is Z.
module top;
  bit a;
  wire y = a;
  wire copy = $sampled(y);
  initial begin
    a = 1;
    #0 $display("%b %b %b", y, copy, $sampled(y));
    #2 #0 $display("%b %b %b", y, copy, $sampled(y));
  end
endmodule
// CHECK: 1 x x
// CHECK-NEXT: 1 1 1
