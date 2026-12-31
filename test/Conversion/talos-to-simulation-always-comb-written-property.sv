// RUN: talos -emit-sim %s -o - | FileCheck %s

// The class reads add nothing to always_comb, even for a different property.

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
// CHECK-NOT: simulation.managed.watch
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
