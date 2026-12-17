// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-simplify-bodies{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 9.6.2, 4.3: a named-block activation that no `disable`
// targets and that registers no boundary has no user-visible effect; its
// enter/leave pair is removed. A disabled target keeps its activation. A task
// enable runs the callee in the caller's process (13.3): a callee that cannot
// enqueue a deferred report (16.4.1) and holds no disabled activation leaves
// the caller's block unobservable. A reporting callee, also through a function
// it calls, keeps it, and so does a disabled task activation: only disabling
// the procedure's outermost scope flushes pending reports (16.4.4).
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
module {
  simulation.design @unused_control {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "unrolled"
    simulation.code_unit.decl 3 in 0 initial hierarchy "reader"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %p0 = simulation.spawn @unrolled(%ctx, %a, %b) : !simulation.context, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @reader(%ctx, %b) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @unrolled
    // CHECK-NOT: simulation.control.
    // CHECK: simulation.ref.store
    // CHECK-NOT: simulation.control.
    // CHECK: simulation.suspend.change
    simulation.func private @unrolled(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      %v = simulation.ref.load %a : !ref -> !bit
      simulation.ref.store %v to %b {simulation.continuous_store} : !bit, !ref
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %b : !ref -> !bit
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%b"
      simulation.display %ctx to %stdout(%format, %v) newline = true radix = <binary> flags = [0, 0] : !simulation.bytes, !bit
      simulation.return
    }
  }
  simulation.design @disabled_target {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "unrolled"
    simulation.code_unit.decl 3 in 0 initial hierarchy "reader"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %p0 = simulation.spawn @unrolled(%ctx, %a, %b) : !simulation.context, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @reader(%ctx, %b) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @disabled_target
    // CHECK: simulation.control.enter 7
    // CHECK: simulation.control.leave
    simulation.func private @unrolled(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      %v = simulation.ref.load %a : !ref -> !bit
      simulation.ref.store %v to %b {simulation.continuous_store} : !bit, !ref
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    // CHECK: simulation.control.disable 7
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %b : !ref -> !bit
      simulation.control.disable 7 <{hierarchical = true}>
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%b"
      simulation.display %ctx to %stdout(%format, %v) newline = true radix = <binary> flags = [0, 0] : !simulation.bytes, !bit
      simulation.return
    }
  }
  simulation.design @selected_target {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "unrolled"
    simulation.code_unit.decl 3 in 0 initial hierarchy "reader"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %p0 = simulation.spawn @unrolled(%ctx, %a, %b) : !simulation.context, !ref, !ref -> !simulation.process
      %p1 = simulation.spawn @reader(%ctx, %b) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @selected_target
    // CHECK: simulation.control.enter 7
    // CHECK: simulation.control.leave
    simulation.func private @unrolled(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      %v = simulation.ref.load %a : !ref -> !bit
      simulation.ref.store %v to %b {simulation.continuous_store} : !bit, !ref
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    // CHECK: simulation.control.disable_selected 7
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %b : !ref -> !bit
      %selected = simulation.control.disable_selected 7 <{hierarchical = true}>
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "%b"
      simulation.display %ctx to %stdout(%format, %v) newline = true radix = <binary> flags = [0, 0] : !simulation.bytes, !bit
      simulation.return
    }
  }
  simulation.design @task_without_reports {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "caller"
    simulation.code_unit.decl 3 in 0 task hierarchy "copy"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %b = simulation.context.storage %ctx[1] : !ref
      %p0 = simulation.spawn @caller(%ctx, %a, %b) : !simulation.context, !ref, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @task_without_reports
    // CHECK-LABEL: simulation.func private @caller
    // CHECK-NOT: simulation.control.
    // CHECK: simulation.task.call @copy
    // CHECK-NOT: simulation.control.
    // CHECK: simulation.suspend.change
    simulation.func private @caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      simulation.task.call @copy(%ctx, %a, %b) arguments 3 to ^done : !simulation.context, !ref, !ref
    ^done:
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    simulation.func private @copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %a : !ref -> !bit
      simulation.ref.store %v to %b : !bit, !ref
      simulation.return
    }
  }
  simulation.design @task_with_report {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "caller"
    simulation.code_unit.decl 3 in 0 task hierarchy "check"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %p0 = simulation.spawn @caller(%ctx, %a) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @task_with_report
    // CHECK: simulation.control.enter 7
    // CHECK: simulation.task.call @check
    // CHECK: simulation.control.leave
    simulation.func private @caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      simulation.task.call @check(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    simulation.func private @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %ticket = simulation.assert.deferred_enqueue 1
      simulation.return
    }
  }
  simulation.design @task_with_nested_report {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "caller"
    simulation.code_unit.decl 3 in 0 task hierarchy "relay"
    simulation.code_unit.decl 4 in 0 function hierarchy "check"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %p0 = simulation.spawn @caller(%ctx, %a) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @task_with_nested_report
    // CHECK: simulation.control.enter 7
    // CHECK: simulation.task.call @relay
    // CHECK: simulation.control.leave
    simulation.func private @caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      simulation.task.call @relay(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    simulation.func private @relay(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      simulation.call @check(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.func private @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %ticket = simulation.assert.deferred_enqueue 1
      simulation.return
    }
  }
  simulation.design @disabled_task_activation {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "caller"
    simulation.code_unit.decl 3 in 0 task hierarchy "quit"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %p0 = simulation.spawn @caller(%ctx, %a) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.design @disabled_task_activation
    // CHECK: simulation.control.enter 7
    // CHECK: simulation.task.call @quit
    // CHECK: simulation.control.leave
    simulation.func private @caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %c = simulation.control.enter 7
      simulation.task.call @quit(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.control.leave %c
      simulation.suspend.change %a to ^body : !ref
    }
    // CHECK: simulation.control.enter 9
    // CHECK: simulation.control.disable 9
    simulation.func private @quit(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      %c = simulation.control.enter 9
      simulation.control.disable 9 <{hierarchical = true}>
      simulation.control.leave %c
      simulation.return
    }
  }
}
