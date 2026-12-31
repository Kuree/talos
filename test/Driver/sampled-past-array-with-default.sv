// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 7.12, 16.5.1, 16.9.3: the iterator of an array reduction
// `with` clause binds each element of the default-sampled array on a missing
// initial tick instead of collapsing to the type default 0.
module top;
  int a[2] = '{1, 2};
  int n;
  bit c;
  always #1 c = !c;
  always @(negedge c) begin
    a[0]++;
    a[1]++;
    n++;
  end
  always @(posedge c)
    $display("sum %0d %0d", $past(a.sum()), $past(a.sum() with (item)));
  assert property (@(posedge c) $past(a.sum() with (item)) == (n ? 1 + 2 * n : 3))
    $display("P"); else $display("F");
  initial #8 $finish(0);
endmodule

// CHECK: sum 3 3
// CHECK-NEXT: P
// CHECK-NEXT: sum 3 3
// CHECK-NEXT: P
// CHECK-NEXT: sum 5 5
// CHECK-NEXT: P
// CHECK-NEXT: sum 7 7
// CHECK-NEXT: P
