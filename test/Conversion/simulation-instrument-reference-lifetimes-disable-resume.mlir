// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes)))' | FileCheck %s

// IEEE 1800-2023 9.6.2: a disabled named block resumes after the block, from
// the suspension it waits at. Storage used only after a block that a disable
// alone ends stays owned through the block and is released after its last use
// there; it is not released on the edge into the block, which a control
// boundary's resume continuation shares.

module {
  simulation.design @resumed_owner {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 task hierarchy "top.outer"

    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %init = simulation.aggregate.default : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      simulation.return
    ^body:
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^wait
    }
  }
}

// CHECK-LABEL: simulation.func private @outer
// CHECK: %[[ARRAY:.*]] = simulation.ref.alloc
// CHECK-NOT: simulation.ref.release_owner
// CHECK: simulation.control.boundary %{{.*}} resume ^[[RESUME:bb[0-9]+]] body ^{{bb[0-9]+}}{{ *$}}
// CHECK-NEXT: ^[[RESUME]]:
// CHECK: simulation.ref.load
// CHECK: simulation.ref.release_owner %[[ARRAY]]
// CHECK-NEXT: simulation.return
// CHECK-NOT: simulation.ref.release_owner
