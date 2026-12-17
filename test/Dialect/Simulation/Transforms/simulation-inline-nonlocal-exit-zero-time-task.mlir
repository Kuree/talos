// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=2 synchronous-tasks=true}))' | FileCheck %s

// IEEE 1800-2023 9.6.2, 13.3: a task without time control is called as a
// function, except when a function it calls may exit a named block outside
// the task. The exit then leaves the task's activation, which a function
// copy would not have.
module {
  simulation.design @nonlocal_exit_zero_time {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.leaves"
    simulation.code_unit.decl 4 in 0 task hierarchy "top.stays"
    simulation.code_unit.decl 5 in 0 initial hierarchy "top"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @process(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @f(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.control.disable 2 <{hierarchical = true}>
      %escape = simulation.control.escape_pending
      cf.cond_br %escape, ^abandon, ^continue
    ^abandon:
      %zero = arith.constant 0 : i32
      simulation.control.nonlocal_exit 2
      simulation.return %zero : i32
    ^continue:
      %seven = arith.constant 7 : i32
      simulation.return %seven : i32
    }

    simulation.func private @leaves(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %result = simulation.call @f(%ctx) : (!simulation.context) -> i32
      simulation.ref.store %result to %x : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func private @stays(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %x : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func private @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      simulation.task.call @stays(%ctx) arguments 1 to ^next : !simulation.context
    ^next:
      simulation.task.call @leaves(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func private @leaves(
// CHECK: simulation.control.disable 2
// CHECK-NEXT: %[[ESCAPE:.+]] = simulation.control.escape_pending
// CHECK-NEXT: cf.cond_br %[[ESCAPE]], ^[[END:bb[0-9]+]], ^{{bb[0-9]+$}}
// CHECK-NEXT: ^[[END]]:
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @process(
// CHECK-NOT: simulation.task.call @stays
// CHECK: simulation.task.call @leaves
// CHECK-NOT: nonlocal_exit
