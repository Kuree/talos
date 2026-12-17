// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=0}))' | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7: a function disables top.P.B, which neither its
// caller nor the caller's process entered. A fork child of a task B called,
// or a task such a child runs, inherited the block: the disable kills the
// child, and its activation ends on the function's escape edge instead of
// continuing after the call. A process that runs the function never inherits
// a block, so its escape edge stays the call continuation.
module {
  simulation.design @nonlocal_exit_inherited {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.T.$fork"
    simulation.code_unit.decl 3 in 0 task hierarchy "top.U"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.Q"

    simulation.func private @f(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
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

    simulation.func @child(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %result = simulation.call @f(%ctx) : (!simulation.context) -> i32
      simulation.ref.store %result to %x : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func @task(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %result = simulation.call @f(%ctx) : (!simulation.context) -> i32
      simulation.ref.store %result to %y : i32, !simulation.ref<i32>
      simulation.return
    }

    simulation.func @process(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %z = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %result = simulation.call @f(%ctx) : (!simulation.context) -> i32
      simulation.ref.store %result to %z : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}

// CHECK-LABEL: simulation.func @child(
// CHECK: simulation.control.disable 2
// CHECK-NEXT: %[[ESCAPE:.+]] = simulation.control.escape_pending
// CHECK-NEXT: cf.cond_br %[[ESCAPE]], ^[[END:bb[0-9]+]], ^[[GO:bb[0-9]+]]
// CHECK: ^[[END]]:
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
// CHECK: ^[[GO]]:
// CHECK: simulation.ref.store
// CHECK-NOT: nonlocal_exit

// CHECK-LABEL: simulation.func @task(
// CHECK: simulation.control.disable 2
// CHECK-NEXT: %[[ESCAPE:.+]] = simulation.control.escape_pending
// CHECK-NEXT: cf.cond_br %[[ESCAPE]], ^[[END:bb[0-9]+]], ^[[GO:bb[0-9]+]]
// CHECK: ^[[END]]:
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.return
// CHECK: ^[[GO]]:
// CHECK: simulation.ref.store
// CHECK-NOT: nonlocal_exit

// CHECK-LABEL: simulation.func @process(
// CHECK: simulation.control.disable 2
// CHECK-NEXT: %[[ESCAPE:.+]] = simulation.control.escape_pending
// CHECK-NEXT: cf.cond_br %[[ESCAPE]], ^[[ABANDON:bb[0-9]+]], ^[[GO:bb[0-9]+]]
// CHECK: ^[[ABANDON]]:
// CHECK: cf.br ^[[JOIN:bb[0-9]+]](
// CHECK: ^[[JOIN]](%{{.+}}: i32):
// CHECK-NEXT: simulation.ref.store
// CHECK-NOT: nonlocal_exit
