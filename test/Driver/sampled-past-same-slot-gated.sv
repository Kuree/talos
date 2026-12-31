// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3: $past selects a strictly prior qualified clock tick.
// Two rising edges in the same time slot must both see the same earlier sample.
module top;
  bit c;
  int n;
  always @(posedge c)
    $display("%0t: %0d", $time, $past(n, 1, n[0]));
  initial begin
    #1 n = 1;
    #1 c = 1; #0 c = 0; #0 c = 1;
    #1 c = 0; n = 2;
    #1 c = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: 2: 0
// CHECK-NEXT: 2: 0
// CHECK-NEXT: 4: 1
