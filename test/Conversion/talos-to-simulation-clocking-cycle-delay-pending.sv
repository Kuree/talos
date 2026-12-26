// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.11: ##N waits for N clocking block events, and 14.13
// triggers that event in the Observed region. When this time step's event is
// still to come, it is the first of them, as for @(cb) (14.10).

// A module procedure woken by the clocking event itself waits for zero time
// for this time step's event, not for the next edge.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[WOKE0:bb[0-9]+]] {{.*}}{schedule.procedural_event_wait
// CHECK-NEXT: ^[[WOKE0]]:
// CHECK-NEXT: %[[ZERO0:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[ZERO0]] to ^[[DONE0:bb[0-9]+]] <{resume_region = 9 : i32
// CHECK-NEXT: ^[[DONE0]]:
// CHECK: simulation.ref.store
// After @(cb) the clock may have changed again in this time step, so ##1 asks
// the runtime whether another event is still to come.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: ^[[CB1:bb[0-9]+]]: // 2 preds
// CHECK-NEXT: %[[PENDING1:.+]] = simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %[[PENDING1]], ^[[ZERO1:bb[0-9]+]], ^[[EDGE1:bb[0-9]+]]
// CHECK: ^[[DONE1:bb[0-9]+]]: // 2 preds
// CHECK: simulation.ref.store
// CHECK: ^[[ZERO1]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[DONE1]] <{resume_region = 9 : i32
// CHECK-NEXT: ^[[EDGE1]]:
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[DONE1]] <{resume_region = 9 : i32
// Elsewhere the runtime tells whether this time step's event is still to come.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.delay
// CHECK: %[[PENDING2:.+]] = simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %[[PENDING2]], ^[[ZERO2:bb[0-9]+]], ^[[EDGE2:bb[0-9]+]]
// CHECK: ^[[ZERO2]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[DONE2:bb[0-9]+]] <{resume_region = 9 : i32
// CHECK-NEXT: ^[[EDGE2]]:
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[DONE2]] <{resume_region = 9 : i32
// The pending event is the first of ##2. For the second the runtime tells.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[WOKE3:bb[0-9]+]] {{.*}}{schedule.procedural_event_wait
// CHECK-NEXT: ^[[WOKE3]]:
// CHECK: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[COUNT3:bb[0-9]+]](%{{.+}} : i32) <{resume_region = 9 : i32
// CHECK: ^[[NEXT3:bb[0-9]+]](%[[LEFT3:.+]]: i32):
// CHECK-NEXT: %[[PENDING3:.+]] = simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %[[PENDING3]], ^[[ZERO3:bb[0-9]+]], ^[[EDGE3:bb[0-9]+]]
// CHECK-NEXT: ^[[COUNT3]](%{{.+}}: i32):
// CHECK: cf.cond_br %{{.+}}, ^[[NEXT3]](%{{.+}} : i32), ^{{bb[0-9]+}}
// CHECK-NEXT: ^[[ZERO3]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[COUNT3]](%[[LEFT3]] : i32) <{resume_region = 9 : i32
// CHECK-NEXT: ^[[EDGE3]]:
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[COUNT3]](%[[LEFT3]] : i32) <{resume_region = 9 : i32
// In a loop, later iterations come after this time step's event, so the
// runtime tells for each ##1.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: ^{{bb[0-9]+}}(%{{.+}}: i64): // 2 preds
// CHECK: simulation.clocking_block_event.pending posedge
// A positive dynamic count first waits for zero time for this time step's
// event, then counts the rest.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: cf.cond_br %{{.+}}, ^[[FIRST5:bb[0-9]+]], ^{{bb[0-9]+}}
// CHECK: ^[[FIRST5]]:
// CHECK: simulation.suspend.delay %{{.+}} to ^{{bb[0-9]+}}(%{{.+}} : i32) <{resume_region = 9 : i32

module top;
  bit clk;
  int n;
  clocking cb @(posedge clk); endclocking
  default clocking cb;
  initial begin @(posedge clk); ##1; n = 1; end
  initial begin @(cb); ##1; n = 2; end
  initial begin #7; ##1; n = 3; end
  initial begin @(posedge clk); ##2; n = 4; end
  initial begin @(posedge clk); repeat (3) ##1; n = 5; end
  initial begin @(posedge clk); ##(n); n = 6; end
endmodule
