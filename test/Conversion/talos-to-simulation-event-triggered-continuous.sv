// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 10.3, 15.5.3: a continuous assignment or port connection
// reading e.triggered watches the event through a managed event watch, so it
// reevaluates when e is triggered and when e.triggered returns to 0 in the
// next time step.

module child(input bit p);
endmodule

module top;
  event e;
  wire y;
  assign y = e.triggered;
  child u(e.triggered);
endmodule

// CHECK: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %[[EV1:arg[0-9]+]]: !simulation.event
// CHECK: simulation.event.triggered %[[EV1]]
// CHECK: %[[W1:[0-9]+]] = simulation.managed.watch event %[[EV1]] : !simulation.event
// CHECK: simulation.suspend.change %[[W1]] to

// CHECK: simulation.func private @unit_{{[0-9]+}}(%arg0: !simulation.context {{.*}}, %[[EV2:arg[0-9]+]]: !simulation.event
// CHECK: simulation.event.triggered %[[EV2]]
// CHECK: %[[W2:[0-9]+]] = simulation.managed.watch event %[[EV2]] : !simulation.event
// CHECK: simulation.suspend.change %[[W2]] to
