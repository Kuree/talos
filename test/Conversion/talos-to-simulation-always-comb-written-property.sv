// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1(b): always_comb is not sensitive to what it also
// writes. A class property that a nonblocking assignment writes used to stay
// watched, so the block's own update woke it again without end.

class C;
  int v;
  int w;
endclass

module top;
  C c = new;
  always_comb c.v <= c.v + c.w;
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[V:.+]] = simulation.class.field_ref %{{.+}}_field_0]
// CHECK: %[[W:.+]] = simulation.class.field_ref %{{.+}}_field_1]
// CHECK: simulation.managed.nba.enqueue %{{.+}} to %[[V]]
// CHECK-NEXT: %[[WATCH:.+]] = simulation.managed.watch field %[[W]]
// CHECK-NEXT: simulation.suspend.any %arg1, %[[WATCH]] edges
