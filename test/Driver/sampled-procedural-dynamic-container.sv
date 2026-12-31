// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 16.5.1: procedural $sampled on statically indexed dynamic
// containers and queues reads the Preponed snapshot, while automatic indices
// and const' casts keep working without rejection.
module top;
  bit c, t;
  int a[] = '{11};
  int q[$] = '{11, 22};
  int q2[$] = '{1, 2};
  int idx = 1, n = 0;

  always #5 c = !c;
  always @(posedge c) begin
    a[0]++;
    t <= !t;
  end
  always @(negedge c) begin
    n++;
    if (n == 1)
      q2 = '{10, 12};
  end

  always @(posedge c)
    $display("with %0d", $sampled(q2.sum() with (item + $past(n))));
  always @(t) $display("dyn %0d", $sampled(a[0]));
  assert property (@(t) a[0] == 11)
    $display("act P %0d", $sampled(a[0]));
  else
    $display("act F %0d", $sampled(a[0]));

  initial begin
    #1;
    for (int i = 0; i < 2; i++)
      $display("loop %0d", $sampled(q[i]));
    $display("cast %0d", $sampled(q[const'(idx)]));
    idx = 0;
    #1;
    $display("cast %0d", $sampled(q[const'(idx)]));
    #24 $finish(0);
  end
endmodule

// CHECK: loop 11
// CHECK-NEXT: loop 22
// CHECK-NEXT: cast 22
// CHECK-NEXT: cast 11
// CHECK-NEXT: with 3
// CHECK-NEXT: dyn 11
// CHECK-NEXT: act P 11
// CHECK-NEXT: with 22
// CHECK-NEXT: dyn 12
// CHECK-NEXT: act F 12
// CHECK-NEXT: with 24
// CHECK-NEXT: dyn 13
// CHECK-NEXT: act F 13
