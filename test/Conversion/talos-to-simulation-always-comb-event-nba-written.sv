// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1 b: always_comb does not watch what it writes. An
// event-controlled nonblocking assignment is made by a helper process that
// waits for the event, but the write is still the block's own, so the block
// watches m[2] and not m[1], and c but not a or b, each part of the
// concatenation it writes.

module top;
  logic [3:0] m [0:3];
  event e;
  always_comb m[1] <= @(e) m[1] + m[2];
  logic [3:0] a, b, c;
  always_comb {a, b} <= @(e) {a, b} + c;
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[M1:.*]] = simulation.ref.subelement %arg1{{\[\[}}1]]
// CHECK: %[[M2:.*]] = simulation.ref.subelement %arg1{{\[\[}}2]]
// CHECK: simulation.spawn @unit_0.$nba_event.{{[0-9]+}}(%arg0, %[[M1]],
// CHECK-NOT: %[[M1]] to
// CHECK: simulation.suspend.change %[[M2]] to
// CHECK-NOT: %[[M1]] to
// CHECK: }

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.spawn @unit_1.$nba_event.{{[0-9]+}}(%arg0, %arg1, %arg2,
// CHECK-NEXT: simulation.suspend.change %arg3 to
