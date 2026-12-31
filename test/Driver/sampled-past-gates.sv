// RUN: talos --std=1800-2023 -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Identical gates count the same ticks. Only even ticks qualify in the
// last column (16.9.3).
module top;
  bit c;
  bit [1:0] ok = 2;
  int n;
  always #2 c = !c;
  always @(negedge c) n++;
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d %0d", $past($past(n + i, 1, n < 12), 1, n < 12),
               $past($past(n + i, 1, ok[1]), 1, ok[1]),
               $past($past(n + i, 1, !n[0]), 1, !n[0]));
  initial #27 $finish(0);
endmodule

// CHECK:      0 0 0
// CHECK-NEXT: 0 0 0
// CHECK-NEXT: 0 0 0
// CHECK-NEXT: 1 1 0
// CHECK-NEXT: 2 2 0
// CHECK-NEXT: 3 3 2
// CHECK-NEXT: 4 4 2
