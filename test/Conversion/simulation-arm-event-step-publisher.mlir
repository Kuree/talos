// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-arm-event-combinational))' | FileCheck %s

// The order of a process that samples before all others is a part of its
// meaning (IEEE 1800-2023 14.13, 16.5.1), so it is not combined with
// combinational logic: it waits for its event alone. The same process without
// the mark is armed.
// CHECK-LABEL: simulation.func private @publish
// CHECK-NOT: schedule.arming_guard
// CHECK: simulation.suspend.change %arg1
// CHECK-NOT: schedule.arming_guard
// CHECK-LABEL: simulation.func private @plain
// CHECK: schedule.arming_guard
!bit = !simulation.ref<i1>
!ref = !simulation.ref<i8>
module {
  simulation.design @arming {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "publish"
    simulation.code_unit.decl 3 in 0 always hierarchy "plain"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %step = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %z = simulation.context.storage %ctx[3] : !ref
      %p0 = simulation.spawn @publish(%ctx, %step, %a, %y) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @plain(%ctx, %step, %a, %z) : !simulation.context, !bit, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @publish(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {simulation.clocking_edge_sampler} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^body : !bit
    ^body:
      %v = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %v to %y : i8, !ref
      cf.br ^wait
    }
    simulation.func private @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %step: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %step to ^body : !bit
    ^body:
      %v = simulation.ref.load %a : !ref -> i8
      simulation.ref.store %v to %y : i8, !ref
      cf.br ^wait
    }
  }
}
