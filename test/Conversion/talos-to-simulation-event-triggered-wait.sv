// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2, 15.5.3: a wait condition reading the triggered state
// of an event that an object holds, itself or through a function it calls, is
// evaluated again when that event is triggered, which changes no variable. The
// wait watches the event it reads, loaded again at the wait, where a null
// object gives the null event. A module event is the observer's own
// dependency.

class C;
  event ev;
endclass

module top;
  C c;
  event e;
  function automatic bit fired(); return c.ev.triggered; endfunction
  initial begin
    c = new;
    wait (c != null && c.ev.triggered);
    wait (fired());
    wait (e.triggered);
  end
endmodule

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg1, %arg1, %[[FIELD:[0-9]+]], %[[WATCH:[0-9]+]] :
// CHECK: %[[CALLEE:[0-9]+]] = simulation.managed.watch event %{{[0-9]+}} : !simulation.event
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[CALLEE]]
// CHECK-NEXT: simulation.event.triggered
// CHECK: %[[FIELD]] = simulation.managed.watch field
// CHECK-NEXT: %[[ISNULL:[0-9]+]] = simulation.managed.is_null
// CHECK-NEXT: %[[NONE:[0-9]+]] = simulation.event.null
// CHECK-NEXT: cf.cond_br %[[ISNULL]], ^bb{{[0-9]+}}(%[[NONE]] : !simulation.event), ^bb
// CHECK: ^bb{{[0-9]+}}(%[[EVENT:[0-9]+]]: !simulation.event):
// CHECK-NEXT: %[[WATCH]] = simulation.managed.watch event %[[EVENT]] : !simulation.event
// CHECK: simulation.observer.bind @observer_{{[0-9_]+}} values(%arg2, %arg2 : !simulation.event, !simulation.event)

// CHECK-LABEL: simulation.func private @observer_
// CHECK: %[[OBSERVED:[0-9]+]] = simulation.managed.watch event %{{[0-9]+}} : !simulation.event
// CHECK-NEXT: simulation.observer.managed_read %arg0, %[[OBSERVED]]
// CHECK-NEXT: simulation.event.triggered

// CHECK: simulation.func private @observer_{{[0-9_]+}}(%arg0: !simulation.context {{.*}}, %arg1: !simulation.event
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.event.triggered %arg1
