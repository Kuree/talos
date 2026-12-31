// RUN: talos -emit-sim -O0 %s -o - | FileCheck %s

// IEEE 1800-2023 16.5.1: a sampled value belongs to a whole time step. One
// process, which a new step wakes, updates the copy that the continuous
// assignment reads (10.3.2). No other process publishes a `$sampled` value.
// CHECK: simulation.storage.decl [[STEP:[0-9]+]] in 0 : i1 design hierarchy "__talos_time_step" {{.*}}observability = 0
// CHECK: simulation.storage.decl [[COPY:[0-9]+]] in 0 : i8 design hierarchy "__talos_sampled_val.0" {{.*}}observability = 0
// CHECK-NOT: __talos_sampled_watch
// CHECK-LABEL: simulation.func @__talos_root
// CHECK: %[[BIT:.+]] = simulation.context.storage %arg0[[[STEP]]]
// CHECK: simulation.time_step.notify %[[BIT]]
// CHECK: simulation.spawn @__talos_sampled_publish(
// CHECK-LABEL: simulation.func private @__talos_sampled_publish
// CHECK: simulation.suspend.change %arg1 to ^[[NEXT:[a-z0-9]+]]
// CHECK: ^[[NEXT]]:
// CHECK: %[[NEW:.+]] = simulation.assert.sampled_read %arg0 from %arg2
// CHECK: %[[OLD:.+]] = simulation.ref.load %arg3
// CHECK: arith.cmpi ne, %[[NEW]], %[[OLD]]
// CHECK: simulation.ref.store %[[NEW]] to %arg3
// CHECK-LABEL: simulation.func private @unit_0
// CHECK-NOT: simulation.assert.sampled_read
// CHECK: simulation.ref.load %arg3
// CHECK: simulation.suspend.change %arg3 to
module top;
  byte a, y;
  assign y = $sampled(a);
endmodule
