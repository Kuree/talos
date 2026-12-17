// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg)))' | FileCheck %s

// IEEE 1800-2023 9.6.2: a named block that can be disabled runs under a
// control boundary, and its body runs synchronously only up to its first
// suspension. After a task call or a delay in it, or at the resume block of
// a block left by a disable, a value from before the suspension is restored
// from the frame: it becomes a continuation or resume operand, as on any
// other suspension path, instead of being used directly. A body takes no
// successor operands, so a value its entry needs is threaded into the block
// of its boundary.

module {
  simulation.design @boundary_suspension {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 task hierarchy "top.inner"
    simulation.code_unit.decl 2 in 0 task hierarchy "top.outer"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.nested"
    simulation.code_unit.decl 4 in 0 task hierarchy "top.loop"
    simulation.code_unit.decl 5 in 0 task hierarchy "top.chain"

    simulation.func private @inner(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }

    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      %slot = simulation.ref.alloc %a : i32 -> !simulation.ref<i32>
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^exit body ^body
    ^exit:
      simulation.return
    ^body:
      %before = simulation.ref.load %slot : !simulation.ref<i32> -> i32
      simulation.task.call @inner(%ctx, %activation) arguments 1 to ^after : !simulation.context, !simulation.control
    ^after(%resumed: !simulation.control):
      %after = simulation.ref.load %slot : !simulation.ref<i32> -> i32
      simulation.control.leave %resumed
      cf.br ^exit
    }

    // The inner block is left only by a disable from elsewhere: its resume
    // block, inside the outer block, runs after the delay.
    simulation.func private @nested(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %slot = simulation.ref.alloc %a : i32 -> !simulation.ref<i32>
      %delay = simulation.time.constant 1
      %outer = simulation.control.enter 1
      simulation.control.boundary %outer resume ^exit body ^outer_body
    ^exit:
      simulation.return
    ^outer_body:
      %inner = simulation.control.enter 2
      simulation.control.boundary %inner resume ^inner_resume body ^inner_body
    ^inner_resume:
      %after = simulation.ref.load %slot : !simulation.ref<i32> -> i32
      simulation.control.leave %outer
      cf.br ^exit
    ^inner_body:
      simulation.suspend.delay %delay to ^again
    ^again:
      cf.br ^inner_body
    }

    // A value from before the loop reaches the body of a block in the loop
    // after the loop's delay.
    simulation.func private @loop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %storage = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      cf.br ^header
    ^header:
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^resume body ^body
    ^body:
      simulation.ref.store %square to %storage : i32, !simulation.ref<i32>
      simulation.control.leave %activation
      cf.br ^resume
    ^resume:
      simulation.suspend.delay %delay to ^next
    ^next:
      cf.br ^header
    }

    // The same through two nested bodies: the inner body's value is threaded
    // into the block of the outer boundary.
    simulation.func private @chain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 5 : i64}> {
      %storage = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      cf.br ^header
    ^header:
      %outer = simulation.control.enter 1
      simulation.control.boundary %outer resume ^next body ^outer_body
    ^outer_body:
      %inner = simulation.control.enter 2
      simulation.control.boundary %inner resume ^inner_resume body ^inner_body
    ^inner_body:
      simulation.ref.store %square to %storage : i32, !simulation.ref<i32>
      simulation.control.leave %inner
      cf.br ^inner_resume
    ^inner_resume:
      simulation.control.leave %outer
      cf.br ^next
    ^next:
      simulation.suspend.delay %delay to ^header
    }
  }
}

// CHECK-LABEL: simulation.func private @outer
// CHECK: %[[SLOT:.*]] = simulation.ref.alloc
// CHECK: simulation.ref.load %[[SLOT]]
// CHECK: simulation.task.call @inner({{.*}}, %[[SLOT]]) arguments 1 to ^[[AFTER:bb[0-9]+]]
// CHECK: ^[[AFTER]]({{.*}}, %[[LANE:.*]]: !simulation.ref<i32>):
// CHECK-NEXT: simulation.ref.load %[[LANE]]

// CHECK-LABEL: simulation.func private @nested
// CHECK: %[[NESTED_SLOT:.*]] = simulation.ref.alloc
// CHECK: simulation.control.boundary {{.*}} resume ^[[INNER_RESUME:bb[0-9]+]](%[[NESTED_SLOT]],
// CHECK: ^[[INNER_RESUME]](%[[RESTORED:[^:]*]]: !simulation.ref<i32>,
// CHECK-NEXT: simulation.ref.load %[[RESTORED]]

// CHECK-LABEL: simulation.func private @loop
// CHECK: %[[SQUARE:.*]] = arith.muli
// CHECK: cf.br ^[[HEADER:bb[0-9]+]](%[[SQUARE]] : i32)
// CHECK: ^[[HEADER]](%[[CARRIED:.*]]: i32):
// CHECK: simulation.control.boundary %{{.*}} resume ^{{bb[0-9]+}}(%[[CARRIED]] : i32) body ^[[BODY:bb[0-9]+]]
// CHECK-NEXT: ^[[BODY]]:
// CHECK: simulation.ref.store %[[CARRIED]]

// CHECK-LABEL: simulation.func private @chain
// CHECK: %[[CHAIN_SQUARE:.*]] = arith.muli
// CHECK: cf.br ^[[CHAIN_HEADER:bb[0-9]+]](%[[CHAIN_SQUARE]] : i32)
// CHECK: ^[[CHAIN_HEADER]](%[[CHAIN_CARRIED:.*]]: i32):
// CHECK: simulation.control.boundary {{.*}} body ^[[OUTER_BODY:bb[0-9]+]]
// CHECK-NEXT: ^[[OUTER_BODY]]:
// CHECK: simulation.control.boundary {{.*}} body ^[[INNER_BODY:bb[0-9]+]]
// CHECK-NEXT: ^[[INNER_BODY]]:
// CHECK: simulation.ref.store %[[CHAIN_CARRIED]]
