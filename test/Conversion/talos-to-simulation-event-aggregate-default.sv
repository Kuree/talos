// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 6.17, Table 6-7: an event declared without an initial value
// is initialized to a new synchronization object, also each event an unpacked
// array in a class object holds. The constructor stores an array holding two
// new events, which one operation creates.

class C;
  event evs[2];
endclass

module top;
  C c = new;
  initial -> c.evs[1];
endmodule

// CHECK-LABEL: simulation.func private @__talos_class_{{.*}}_C_implicit_new(
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default : !simulation.unpacked_array<0 : 1 x !simulation.event>
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_events %[[DEFAULT]]
// CHECK-NEXT: %[[FIELD:.*]] = simulation.class.field_ref
// CHECK-NEXT: simulation.managed.store %[[CREATED]] to %[[FIELD]]
