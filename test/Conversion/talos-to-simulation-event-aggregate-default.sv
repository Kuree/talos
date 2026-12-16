// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 6.17, Table 6-7: an event declared without an initial value
// is initialized to a new synchronization object, also each event an unpacked
// array in a class object holds. The constructor stores an array holding two
// new events.

class C;
  event evs[2];
endclass

module top;
  C c = new;
  initial -> c.evs[1];
endmodule

// CHECK-LABEL: simulation.func private @__talos_class_{{.*}}_C_implicit_new(
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default : !simulation.unpacked_array<0 : 1 x !simulation.event>
// CHECK-NEXT: %[[E0:.*]] = simulation.event.create
// CHECK-NEXT: %[[WITH0:.*]] = simulation.aggregate.insert %[[E0]] into %[[DEFAULT]][0]
// CHECK-NEXT: %[[E1:.*]] = simulation.event.create
// CHECK-NEXT: %[[WITH1:.*]] = simulation.aggregate.insert %[[E1]] into %[[WITH0]][1]
// CHECK-NEXT: %[[FIELD:.*]] = simulation.class.field_ref
// CHECK-NEXT: simulation.managed.store %[[WITH1]] to %[[FIELD]]
