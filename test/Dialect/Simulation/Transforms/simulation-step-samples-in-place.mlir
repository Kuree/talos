// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s
// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=full' | FileCheck %s --check-prefix=FULL

// The process that a new time step wakes runs before any other of the step. A
// variable that only a nonblocking assignment writes after time 0 still has its
// value from before the step then (IEEE 1800-2023 4.4.2.4, 16.5.1). A variable
// that a blocking assignment writes later may have changed, so its sampled
// value needs the snapshot. A VPI application can write any variable.
// CHECK-LABEL: simulation.func private @publish
// CHECK-DAG: simulation.ref.load %arg2
// CHECK-DAG: simulation.assert.sampled_read %arg0 from %arg3
// CHECK-NOT: simulation.assert.sampled_read %arg0 from %arg2
// A process that waits for something else as well may run later in the step.
// CHECK-LABEL: simulation.func private @other
// CHECK: simulation.assert.sampled_read %arg0 from %arg2
// FULL-LABEL: simulation.func private @publish
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg2
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg3
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module {
  simulation.design @samples {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "publish"
    simulation.code_unit.decl 3 in 0 always hierarchy "other"
    simulation.code_unit.decl 4 in 0 initial hierarchy "writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %step = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %b = simulation.context.storage %ctx[2] : !ref
      %y = simulation.context.storage %ctx[3] : !ref
      simulation.time_step.notify %step : !bit
      %p0 = simulation.spawn @publish(%ctx, %step, %a, %b, %y) : !simulation.context, !bit, !ref, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @other(%ctx, %step, %a, %b, %y) : !simulation.context, !bit, !ref, !ref, !ref -> !simulation.process
      %p2 = simulation.spawn @writer(%ctx, %a, %b) : !simulation.context, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^copy : !bit
    ^copy:
      %0 = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i8
      %1 = simulation.assert.sampled_read %ctx from %b : (!simulation.context, !ref) -> i8
      %2 = arith.addi %0, %1 : i8
      simulation.ref.store %2 to %y : i8, !ref
      cf.br ^wait
    }
    simulation.func private @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.any %step, %b edges [0, 0] to ^copy : !bit, !ref
    ^copy:
      %0 = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i8
      simulation.ref.store %0 to %y : i8, !ref
      cf.br ^wait
    }
    // The blocking assignment to %a runs at time 0, before any later step.
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant 1 : i8
      simulation.ref.store %one to %a : i8, !ref
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^later
    ^later:
      %two = arith.constant 2 : i8
      simulation.nba.enqueue %two to %a : (i8, !ref) -> ()
      simulation.ref.store %two to %b : i8, !ref
      simulation.return
    }
  }
}
