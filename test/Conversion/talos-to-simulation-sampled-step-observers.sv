// RUN: talos -emit-sim -O0 %s -o - | FileCheck %s

// The event control and the wait read only sampled values. They wait for a
// change of the source and then for the next time step, in which the sampled
// value can differ from the previous one (9.4.2, 9.4.3, 16.5.1). A source that
// changed earlier in this step needs only the second wait. Before that wait they
// ask the runtime for one step, so the other steps cost nothing.
// CHECK: simulation.storage.decl [[STEP:[0-9]+]] in 0 : i1 design hierarchy "__talos_time_step"
// CHECK-NOT: __talos_sampled_val
// CHECK-NOT: simulation.time_step.notify
// CHECK-NOT: simulation.spawn @__talos_sampled_publish
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %arg3: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[STEP]] : i64}
// CHECK: %[[NOW:.+]] = simulation.ref.load %arg4
// CHECK: %[[BEFORE:.+]] = simulation.assert.sampled_read %arg0 from %arg4
// CHECK: %[[CHANGED:.+]] = arith.cmpi ne, %[[NOW]], %[[BEFORE]]
// CHECK: cf.cond_br %[[CHANGED]],
// CHECK: simulation.suspend.change %arg4
// CHECK: simulation.time_step.notify once %arg3
// CHECK-NEXT: simulation.suspend.change %arg3
// CHECK: simulation.call @observer_
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %arg2: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[STEP]] : i64}
// CHECK: simulation.suspend.change %arg3
// CHECK: simulation.time_step.notify once %arg2
// CHECK-NEXT: simulation.suspend.change %arg2
// CHECK: simulation.call @observer_
module top;
  byte a, z;
  always @($sampled(a)) z = a;
  initial wait ($sampled(a) == 4);
endmodule
