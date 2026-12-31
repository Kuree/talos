// RUN: talos -emit-sim -O0 %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2.2, 11.2.2, 16.5.1: the comparison reads the sampled
// value of each array once, and `always @*` waits for both.
// CHECK-LABEL: simulation.func private @unit_0
// CHECK: simulation.suspend.any {{.*}} edges [0, 0] to
// CHECK-COUNT-2: simulation.assert.sampled_read
// CHECK-NOT: simulation.assert.sampled_read
// CHECK: simulation.ref.store
module top;
  typedef struct { int v[2]; int w; } S;
  S a, b;
  bit y;
  always @* y = $sampled(a.v == b.v);
endmodule
