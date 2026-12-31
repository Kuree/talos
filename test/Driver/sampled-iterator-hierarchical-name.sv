// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The iterator of an array method hides a variable of the module with the same
// name. A hierarchical name still denotes the variable, which has its sampled
// value and its default before the first tick (IEEE 1800-2023 7.12, 16.9.3,
// 23.6).
module top;
  bit c;
  int v = 5;
  int a[1][2] = '{'{3, 4}};
  always @(posedge c)
    $display("%0d %0d", $past(a[0].find(v) with (v == $root.top.v).size()),
             $past(a[0].sum(v) with (v + $root.top.v)));
  initial begin
    #1 a[0][1] = 9;
    v = 9;
    $display("%0d", a[0].sum(v) with (v + top.v));
    #1 c = 1;
    #1 c = 0;
    #1 c = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: 30
// CHECK-NEXT: 0 17
// CHECK-NEXT: 1 30
