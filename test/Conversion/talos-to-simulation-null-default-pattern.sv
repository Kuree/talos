// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.9.1-10.9.2: a `default: null` setter gives null to each
// element or member it applies to, through nested arrays and structs, as a
// null of that element's own type: an event, a class handle, a chandle. An
// associative array's `default: null` is its default for missing entries.

class C;
endclass

typedef struct { event a[2]; C c; chandle h; int k; } s_t;

module top;
  s_t s = '{default: null, k: 3};
  event aa[int] = '{default: null};
  initial $display("%0d %0d %0d", s.a[1] == null, s.k, aa[2] == null);
endmodule

// CHECK-LABEL: simulation.func private @unit_
// CHECK: %[[EVENT:.*]] = simulation.event.null{{ *$}}
// CHECK-NEXT: %[[CLASS:.*]] = simulation.class.null : !simulation.class_handle<@__talos_class_{{.*}}C>
// CHECK-NEXT: %[[CHANDLE:.*]] = simulation.chandle.null
// CHECK: %[[EVENTS:.*]] = simulation.aggregate.construct %[[EVENT]], %[[EVENT]] :
// CHECK-NEXT: simulation.aggregate.construct %[[EVENTS]], %[[CLASS]], %[[CHANDLE]], %{{.*}} :

// CHECK-LABEL: simulation.func private @unit_
// CHECK: %[[NULL:.*]] = simulation.event.null{{ *$}}
// CHECK: %[[ARRAY:.*]] = simulation.assoc.create
// CHECK-NEXT: simulation.assoc.set_default %[[ARRAY]], %[[NULL]]
