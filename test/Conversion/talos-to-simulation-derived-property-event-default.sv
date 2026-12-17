// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 8.7: after super.new() completes, each property is set to
// its default before the rest of the constructor runs. The default of a
// struct holding an event takes two operations (6.17), both of which belong
// to the property initialization; the constructor compiles.

typedef struct { int k; event e; } item_t;

class Base;
  function new(); endfunction
endclass

class Derived extends Base;
  item_t item;
  function new();
    super.new();
    -> item.e;
  endfunction
endclass

module top;
  initial begin
    Derived d;
    d = new;
  end
endmodule

// CHECK-LABEL: simulation.func private @{{.*}}: !simulation.class_handle<@__talos_class_{{.*}}_Derived>
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_events %[[DEFAULT]]
// CHECK-NEXT: %[[FIELD:.*]] = simulation.class.field_ref
// CHECK-NEXT: simulation.managed.store %[[CREATED]] to %[[FIELD]]
// CHECK: simulation.event.trigger
