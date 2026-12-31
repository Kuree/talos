// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 15.5.3: the wait watches the event its condition
// reads. Here the event is read on one side of a short-circuit operator, with
// an index the wait point cannot read again, so the process reports the event
// where it reads it while it evaluates the condition, and the wait watches it
// through a placeholder dependency.

module top;
  event f[2];
  int j;
  initial wait (j == 1 || f[j].triggered);
endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.observer.reads_begin %arg0
// CHECK: %[[NONE:[0-9]+]] = simulation.managed.watch.null
// CHECK-NEXT: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg2, %arg1, %arg2, %[[NONE]] :
// CHECK: simulation.ref.array_element %arg1
// CHECK: %[[WATCH:[0-9]+]] = simulation.managed.watch event %{{[0-9]+}} : !simulation.event
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[WATCH]]
// CHECK-NEXT: simulation.event.triggered

// A true condition continues without installing the wait (9.4.3).
// CHECK: simulation.observer.reads_discard %arg0
