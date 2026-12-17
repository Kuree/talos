// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 7.3, 6.17: a static unpacked union starts as its first
// member, so the root initializer gives only an event of that member a new
// synchronization object; an event of a later member is no part of the
// default, and the int member of `plain` stays 0.

typedef union { int i; event e; } int_first_t;
typedef union { event e; int i; } event_first_t;

module top;
  int_first_t plain;
  event_first_t first;
  initial begin
    $display("%0d", plain.i);
    -> first.e;
  end
endmodule

// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: %[[EVENT:.*]] = simulation.event.create
// CHECK-NOT: simulation.event.create
// CHECK: simulation.ref.store %[[EVENT]]
// CHECK-NOT: simulation.event.create
// CHECK: simulation.return
