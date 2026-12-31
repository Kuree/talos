// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3: a net can be the gate of $past, or the iff condition of
// its clock, also when the clock is periodic and the history is a register of
// the compiled clock loop.
module top;
  bit c;
  int n;
  wire enable = n[0];
  always #2 c = !c;
  always @(negedge c) n <= n + 1;
  always @(posedge c)
    $display("%0d %0d", $past(n, 1, enable),
             $past(n, 1, , @(posedge c iff enable)));
  initial #19 $finish(0);
endmodule

// CHECK: 0 0
// CHECK-NEXT: 0 0
// CHECK-NEXT: 1 1
// CHECK-NEXT: 1 1
// CHECK-NEXT: 3 3
