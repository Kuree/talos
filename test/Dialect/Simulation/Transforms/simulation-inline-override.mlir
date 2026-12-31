// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=3}))' | FileCheck %s

// An override calls the expression directly on each update (10.6).
// Its result metadata describes the call and can go away with it.
// CHECK-LABEL: simulation.func @update(
// CHECK-NOT: simulation.call
// CHECK: simulation.ref.load
// CHECK: simulation.ref.store
// A sampled read needs the original storage descriptor (16.5.1).
// CHECK: simulation.call @sample(
!ctx = !simulation.context
!ref = !simulation.ref<i32>
module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "top.update"
    simulation.code_unit.decl 2 in 0 observer hierarchy "top.value"
    simulation.code_unit.decl 3 in 0 observer hierarchy "top.sample"
    simulation.func @update(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %src: !ref {simulation.capture_kind = 1 : i32},
        %dst: !ref {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, internal}> {
      %value = simulation.call @value(%ctx, %src) : (!ctx, !ref) -> i32
      simulation.ref.store %value to %dst : i32, !ref
      %sample = simulation.call @sample(%ctx, %src) : (!ctx, !ref) -> i32
      simulation.ref.store %sample to %dst : i32, !ref
      simulation.return
    }
    simulation.func private @sample(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %src: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}>
        attributes {schedule.override_evaluator, simulation.observer_result = 1 : i32} {
      %value = simulation.assert.sampled_read %ctx from %src : (!ctx, !ref) -> i32
      simulation.return %value : i32
    }
    simulation.func private @value(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %src: !ref {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.override_evaluator, simulation.observer_result = 1 : i32} {
      %value = simulation.ref.load %src : !ref -> i32
      simulation.return %value : i32
    }
  }
}
