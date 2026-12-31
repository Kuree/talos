// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3. The foreach index is current. Both
// iterations use the same previous array, also after a skipped tick.
module top;
  int a[2] = '{1, 2};
  int n;
  bit c;
  always #2 c = !c;
  always @(negedge c) begin
    a[0] <= a[0] + 1;
    a[1] <= a[1] + 2;
    n <= n + 1;
  end
  always @(posedge c)
    if (n != 1)
      foreach (a[i]) $display("%0d", $past(a[i]));
  initial #15 $finish(0);
endmodule

// CHECK: 1
// CHECK-NEXT: 2
// CHECK-NEXT: 2
// CHECK-NEXT: 4
// CHECK-NEXT: 3
// CHECK-NEXT: 6
