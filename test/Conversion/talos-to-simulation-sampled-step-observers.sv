// RUN: talos -emit-sim -O0 %s -o - | FileCheck %s

// The event control and the wait read only sampled values. They wait for a
// change of a source, evaluate the expression on the current state, and ask
// the runtime for the next time step only when that result differs from the
// previous sampled value (9.4.2, 9.4.3, 16.5.1).
// CHECK: simulation.storage.decl [[STEP:[0-9]+]] in 0 : i1 design hierarchy "__talos_time_step"
// CHECK-NOT: __talos_sampled_val
// CHECK-NOT: simulation.time_step.notify
// CHECK-NOT: simulation.spawn @__talos_sampled_publish
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg3: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[STEP]] : i64}
// CHECK: ^[[SLEEP:bb[0-9]+]](%[[OLD:.+]]: i8):
// CHECK: %[[NOW:.+]] = simulation.ref.load %arg1
// CHECK-NEXT: %[[CHANGED:.+]] = arith.cmpi ne, %[[NOW]], %[[OLD]]
// CHECK-NEXT: cf.cond_br %[[CHANGED]], ^[[STEP_BB:bb[0-9]+]](%[[OLD]] : i8), ^[[WAIT_BB:bb[0-9]+]](%[[OLD]] : i8)
// CHECK: ^[[WAIT_BB]](%[[WAIT_OLD:.+]]: i8):
// CHECK-NEXT: simulation.suspend.change %arg4 to ^[[SLEEP]](%[[WAIT_OLD]] : i8)
// CHECK: ^[[STEP_BB]](%[[STEP_OLD:.+]]: i8):
// CHECK-NEXT: simulation.time_step.notify once %arg3
// CHECK-NEXT: simulation.suspend.change %arg3 to ^[[TEST_BB:bb[0-9]+]](%[[STEP_OLD]] : i8)
// CHECK: ^[[TEST_BB]](%{{.+}}: i8):
// CHECK-NEXT: simulation.call @observer_
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %arg2: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[STEP]] : i64}
// CHECK: simulation.return
// CHECK-NEXT: ^[[WAIT_SLEEP:bb[0-9]+]]:
// CHECK: simulation.ref.load %arg1
// CHECK: cf.cond_br %{{.+}}, ^[[WAIT_STEP:bb[0-9]+]], ^[[WAIT_CHANGE:bb[0-9]+]]
// CHECK: ^[[WAIT_CHANGE]]:
// CHECK-NEXT: simulation.suspend.change %arg3 to ^[[WAIT_SLEEP]]
// CHECK: ^[[WAIT_STEP]]:
// CHECK-NEXT: simulation.time_step.notify once %arg2
// CHECK-NEXT: simulation.suspend.change %arg2 to ^[[WAIT_TEST:bb[0-9]+]]
// CHECK: ^[[WAIT_TEST]]:
// CHECK-NEXT: simulation.call @observer_
module top;
  byte a, z;
  always @($sampled(a)) z = a;
  initial wait ($sampled(a) == 4);
endmodule
