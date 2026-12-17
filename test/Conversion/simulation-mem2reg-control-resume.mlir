// RUN: talos-opt %s --mem2reg | FileCheck %s
// RUN: talos-opt %s --canonicalize | FileCheck %s --check-prefix=CANON

// IEEE 1800-2023 9.6.2: a disabled named block resumes after the block from
// the suspension it was waiting at, with the values its variables have then.
// mem2reg sees the resume edge as leaving the control boundary itself, so it
// would forward the value a variable had when the block was entered. A slot
// declared outside such a block and written inside it stays in memory when the
// block can suspend; otherwise, and for a slot declared in the block, it is
// promoted.
//
// Canonicalization stores an allocation's initial value again only when the
// allocation is reentered without a reset (6.21), not because the slot is kept
// in memory for the resume edge.

module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 task hierarchy "top.suspending"
    simulation.code_unit.decl 2 in 0 task hierarchy "top.synchronous"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.declared_inside"
    simulation.code_unit.decl 4 in 0 task hierarchy "top.reentered"

    simulation.func private @suspending(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %one = arith.constant 1 : i32
      %eleven = arith.constant 11 : i32
      %delay = simulation.time.constant 10
      %x = simulation.ref.alloc %one : i32 -> !simulation.ref<i32>
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^after body ^body
    ^after:
      %value = simulation.ref.load %x : !simulation.ref<i32> -> i32
      simulation.return
    ^body:
      simulation.ref.store %eleven to %x : i32, !simulation.ref<i32>
      simulation.suspend.delay %delay to ^woken(%activation : !simulation.control)
    ^woken(%resumed: !simulation.control):
      simulation.control.leave %resumed
      cf.br ^after
    }

    simulation.func private @synchronous(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant 1 : i32
      %eleven = arith.constant 11 : i32
      %out = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %x = simulation.ref.alloc %one : i32 -> !simulation.ref<i32>
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^after body ^body
    ^after:
      %value = simulation.ref.load %x : !simulation.ref<i32> -> i32
      simulation.ref.store %value to %out : i32, !simulation.ref<i32>
      simulation.return
    ^body:
      simulation.ref.store %eleven to %x : i32, !simulation.ref<i32>
      simulation.control.leave %activation
      cf.br ^after
    }

    simulation.func private @declared_inside(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %one = arith.constant 1 : i32
      %delay = simulation.time.constant 10
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^after body ^body
    ^after:
      simulation.return
    ^body:
      %y = simulation.ref.alloc %one : i32 -> !simulation.ref<i32>
      %value = simulation.ref.load %y : !simulation.ref<i32> -> i32
      %next = arith.addi %value, %one : i32
      simulation.ref.store %next to %y : i32, !simulation.ref<i32>
      simulation.suspend.delay %delay to ^woken(%activation : !simulation.control)
    ^woken(%resumed: !simulation.control):
      %later = simulation.ref.load %y : !simulation.ref<i32> -> i32
      simulation.control.leave %resumed
      cf.br ^after
    }

    simulation.func private @reentered(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %one = arith.constant 1 : i32
      %delay = simulation.time.constant 10
      %out = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      cf.br ^loop
    ^loop:
      %z = simulation.ref.alloc %one : i32 -> !simulation.ref<i32>
      %value = simulation.ref.load %z : !simulation.ref<i32> -> i32
      %next = arith.addi %value, %one : i32
      simulation.ref.store %next to %z : i32, !simulation.ref<i32>
      simulation.ref.store %next to %out : i32, !simulation.ref<i32>
      simulation.suspend.delay %delay to ^loop
    }
  }
}

// CHECK-LABEL: simulation.func private @suspending
// CHECK: %[[X:.*]] = simulation.ref.alloc
// CHECK: simulation.control.boundary %{{.*}} resume ^[[AFTER:bb[0-9]+]] body
// CHECK: ^[[AFTER]]:
// CHECK-NEXT: simulation.ref.load %[[X]]
// CHECK: simulation.ref.store %{{.*}} to %[[X]]

// CHECK-LABEL: simulation.func private @synchronous
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.control.boundary %{{.*}} resume ^{{bb[0-9]+}}(%{{.*}} : i32) body

// CHECK-LABEL: simulation.func private @declared_inside
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.return

// CANON-LABEL: simulation.func private @suspending
// CANON: simulation.ref.alloc
// CANON-NEXT: simulation.control.enter

// CANON-LABEL: simulation.func private @reentered
// CANON: %[[Z:.*]] = simulation.ref.alloc %[[ONE:.*]] : i32
// CANON-NEXT: simulation.ref.store %[[ONE]] to %[[Z]]
// CANON-NEXT: simulation.ref.load %[[Z]]
