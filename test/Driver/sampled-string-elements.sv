// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1. A fixed array's string elements still hold
// their old values through the step that replaces them.
module top;
  bit c;
  string a[12], b[12];
  assert property (@(posedge c) a == b)
    $display("same"); else $display("different");
  initial begin
    #1 a[11] = "thing";
    c <= 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule
// CHECK: same
// CHECK-NEXT: different
