// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.9.3, 16.14.6.1: $past inside an assertion action block
// resolves to the assertion's leading clocking event and tracks all ticks even
// across disabled attempts.
module top;
  bit c;
  int n;
  always #1 c = !c;
  always @(posedge c) n <= n + 1;
  sequence s; $past(n) + 1 == n; endsequence
  assert property (@(posedge c) disable iff (!$sampled(n[0])) s)
    $display("P %0d", $past(n));
  else
    $display("F");
  initial #12 $finish(0);
endmodule

// CHECK: P 0
// CHECK-NEXT: P 2
// CHECK-NEXT: P 4
