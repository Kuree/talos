// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.2.2: `event a = null` is part of the struct type's
// default, so the simulation type carries it, and a default of the type
// creates new events only for the events without a declared default (6.17):
// none for `only_null_t`, one for `mixed_t`.

typedef struct { event a = null; int k = 2; } only_null_t;
typedef struct { event a = null; event b; } mixed_t;

class holder;
  only_null_t only_null;
  mixed_t mixed;
endclass

module top;
  initial begin
    holder h;
    h = new;
    -> h.mixed.b;
  end
endmodule

// CHECK: #simulation.field<name = "a", type = !simulation.event, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = unit, isSigned = false> : !simulation.event>

// CHECK-LABEL: !simulation.class_handle<@__talos_class_{{.*}}holder>
// CHECK: %[[ONLY_NULL:.*]] = simulation.aggregate.default : !simulation.unpacked_struct<[#simulation.field<name = "a", {{.*}}name = "k"
// CHECK-NOT: simulation.aggregate.create_events %[[ONLY_NULL]]
// CHECK: simulation.managed.store %[[ONLY_NULL]] to
// CHECK: %[[MIXED:.*]] = simulation.aggregate.default : !simulation.unpacked_struct<[#simulation.field<name = "a", {{.*}}name = "b"
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_events %[[MIXED]]
// CHECK: simulation.managed.store %[[CREATED]] to
