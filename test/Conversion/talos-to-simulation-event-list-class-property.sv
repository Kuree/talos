// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2: an event list may name class properties, through a
// handle or, in a method, through this. Each is observed through the object
// that holds it, as a single property is.

class B;
  bit done;
  int n;
  task t();
    @(posedge done or n);
  endtask
endclass

module top;
  B b = new;
  initial @(posedge b.done or b.n);
  initial b.t();
endmodule

// The method's list, through this.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.managed.watch field {{.*}} : !simulation.managed_ref<i1,
// CHECK: simulation.managed.watch field {{.*}} : !simulation.managed_ref<i32,
// CHECK: simulation.suspend.observe {{.*}} edges [1, 0]

// The module's list, through the handle b.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.managed.watch field {{.*}} : !simulation.managed_ref<i1,
// CHECK: simulation.managed.watch field {{.*}} : !simulation.managed_ref<i32,
// CHECK: simulation.suspend.observe {{.*}} edges [1, 0]
