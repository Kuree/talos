// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes)))' | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a named block resumes after the block, so the
// storage of the enclosing task stays live for the whole block: a release
// inside the block before a call that may disable it would be followed by the
// release on the boundary's resume edge.

module {
  simulation.design @disabled_block_owner {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 task hierarchy "top.inner"
    simulation.code_unit.decl 2 in 0 task hierarchy "top.outer"

    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      simulation.control.disable 1 <{hierarchical = true}>
      simulation.return
    }

    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %init = simulation.aggregate.default : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume(%s : !simulation.ref<i32>) body ^body
    ^resume(%r: !simulation.ref<i32>):
      simulation.return
    ^body:
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.task.call @inner(%ctx, %v, %s, %act) arguments 2 to ^after : !simulation.context, i32, !simulation.ref<i32>, !simulation.control
    ^after(%s2: !simulation.ref<i32>, %act2: !simulation.control):
      simulation.control.leave %act2
      cf.br ^resume(%s2 : !simulation.ref<i32>)
    }
  }
}

// CHECK-LABEL: simulation.func private @outer
// CHECK: %[[ARRAY:.*]] = simulation.ref.alloc
// CHECK: simulation.control.boundary {{.*}} resume ^[[RESUME:bb[0-9]+]]({{.*}}, %[[ARRAY]] :
// CHECK-NOT: simulation.ref.release_owner
// CHECK: simulation.task.call @inner
// CHECK-NEXT: ^{{bb[0-9]+}}(
// CHECK-NEXT: simulation.control.leave
// CHECK-NEXT: simulation.ref.release_owner %[[ARRAY]]
// CHECK-NEXT: cf.br
// CHECK-NEXT: ^[[RESUME]]({{.*}}, %[[RESUMED:.*]]: !simulation.ref<
// CHECK-NEXT: simulation.ref.release_owner %[[RESUMED]]
// CHECK-NEXT: cf.br
