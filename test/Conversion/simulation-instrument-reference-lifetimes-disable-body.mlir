// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-instrument-reference-lifetimes)))' | FileCheck %s

// IEEE 1800-2023 9.6.2: a disabled named block resumes after the block, from
// the suspension it waits at, so no release inside the block runs. Storage the
// block allocates once per activation and uses across one of its suspensions
// is allocated where the activation begins, before the block's control
// boundary, and the boundary's resume edge releases it. An initializer the
// block computes cannot move there: the storage starts with its type's default
// (Table 6-7; an empty queue, 7.10) and the declaration stores the initializer. Storage not live across a
// suspension of the block, or allocated on each pass of a loop in it, stays
// where the block declares it.

module {
  simulation.design @block_owner {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 task hierarchy "top.suspended"
    simulation.code_unit.decl 2 in 0 task hierarchy "top.after_wait"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.per_pass"
    simulation.code_unit.decl 4 in 0 task hierarchy "top.computed"
    simulation.code_unit.decl 5 in 0 task hierarchy "top.computed_queue"
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> design

    simulation.func private @suspended(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      simulation.return
    ^body:
      %init = simulation.aggregate.default : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      simulation.ref.store %a to %element : i32, !simulation.ref<i32>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^woken
    ^woken:
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      simulation.control.leave %act
      cf.br ^resume
    }

    simulation.func private @after_wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      simulation.return
    ^body:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^woken
    ^woken:
      %init = simulation.aggregate.default : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      simulation.ref.store %a to %element : i32, !simulation.ref<i32>
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      simulation.control.leave %act
      cf.br ^resume
    }

    simulation.func private @per_pass(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      simulation.return
    ^body:
      cf.br ^pass
    ^pass:
      %init = simulation.aggregate.default : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      simulation.ref.store %a to %element : i32, !simulation.ref<i32>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^woken
    ^woken:
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      cf.br ^pass
    }

    simulation.func private @computed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      simulation.return
    ^body:
      %base = simulation.ref.load %s : !simulation.ref<i32> -> i32
      %init = simulation.aggregate.construct %base, %base, %base, %base : (i32, i32, i32, i32) -> !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>
      %arr = simulation.ref.alloc %init : !simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>> -> !simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>
      %index = arith.extsi %a : i32 to i65
      %element = simulation.ref.array_element %arr[%index] : (!simulation.ref<!simulation.unpacked_array<0 : 3 x i32, #simulation.storage_layout<size = 16, alignment = 4, stride = 4, offsets = []>>>, i65) -> !simulation.ref<i32>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^woken
    ^woken:
      %v = simulation.ref.load %element : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %s : i32, !simulation.ref<i32>
      simulation.control.leave %act
      cf.br ^resume
    }
    simulation.func private @computed_queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 5 : i64}> {
      %s = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.queue<i32, 0>>
      %act = simulation.control.enter 1
      simulation.control.boundary %act resume ^resume body ^body
    ^resume:
      simulation.return
    ^body:
      %init = simulation.ref.load %s : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %q = simulation.ref.alloc %init : !simulation.queue<i32, 0> -> !simulation.ref<!simulation.queue<i32, 0>>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^woken
    ^woken:
      %v = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      simulation.ref.store %v to %s : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.control.leave %act
      cf.br ^resume
    }
  }
}

// CHECK-LABEL: simulation.func private @suspended
// CHECK: %[[ACT:.*]] = simulation.control.enter 1
// CHECK-NEXT: %[[INIT:.*]] = simulation.aggregate.default
// CHECK-NEXT: %[[ARRAY:.*]] = simulation.ref.alloc %[[INIT]]
// CHECK-NEXT: simulation.control.boundary %[[ACT]] resume ^[[EDGE:bb[0-9]+]](%[[ARRAY]] : {{.*}}) body
// CHECK: simulation.control.leave
// CHECK-NEXT: simulation.ref.release_owner %[[ARRAY]]
// CHECK: ^[[EDGE]](%[[HELD:[0-9]+]]: {{.*}}):
// CHECK-NEXT: simulation.ref.release_owner %[[HELD]]
// CHECK-NEXT: cf.br

// CHECK-LABEL: simulation.func private @after_wait
// CHECK: simulation.control.boundary %{{.*}} resume ^{{bb[0-9]+}} body
// CHECK: simulation.suspend.delay
// CHECK: simulation.ref.alloc

// CHECK-LABEL: simulation.func private @per_pass
// CHECK: simulation.control.boundary %{{.*}} resume ^{{bb[0-9]+}} body
// CHECK: cf.br ^[[PASS:bb[0-9]+]]
// CHECK: ^[[PASS]]:
// CHECK-NEXT: simulation.aggregate.default
// CHECK-NEXT: simulation.ref.alloc

// CHECK-LABEL: simulation.func private @computed
// CHECK: %[[ACT:.*]] = simulation.control.enter 1
// CHECK-NEXT: %[[DEFAULT:.*]] = simulation.aggregate.default
// CHECK-NEXT: %[[ARRAY:.*]] = simulation.ref.alloc %[[DEFAULT]]
// CHECK-NEXT: simulation.control.boundary %[[ACT]] resume ^[[EDGE:bb[0-9]+]](%[[ARRAY]] : {{.*}}) body
// CHECK: %[[BASE:.*]] = simulation.ref.load
// CHECK-NEXT: %[[INIT:.*]] = simulation.aggregate.construct %[[BASE]]
// CHECK-NEXT: simulation.ref.store %[[INIT]] to %[[ARRAY]]
// CHECK: ^[[EDGE]](%[[HELD:[0-9]+]]: {{.*}}):
// CHECK-NEXT: simulation.ref.release_owner %[[HELD]]

// CHECK-LABEL: simulation.func private @computed_queue
// CHECK: %[[ACT:.*]] = simulation.control.enter 1
// CHECK-NEXT: %[[EMPTY:.*]] = simulation.managed.null : !simulation.queue<i32, 0>
// CHECK-NEXT: %[[QUEUE:.*]] = simulation.ref.alloc %[[EMPTY]]
// CHECK-NEXT: simulation.control.boundary %[[ACT]] resume ^[[EDGE:bb[0-9]+]](%[[QUEUE]] : {{.*}}) body
// CHECK: %[[INIT:.*]] = simulation.ref.load
// CHECK-NEXT: simulation.ref.store %[[INIT]] to %[[QUEUE]]
// CHECK: simulation.control.leave
// CHECK-NEXT: simulation.ref.release_owner %[[QUEUE]]
// CHECK: ^[[EDGE]](%[[HELD:[0-9]+]]: {{.*}}):
// CHECK-NEXT: simulation.ref.release_owner %[[HELD]]
