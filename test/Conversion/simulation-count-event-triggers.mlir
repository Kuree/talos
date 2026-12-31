// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states{closed-events=true}))' | FileCheck %s

// An always_comb block that reads e.triggered runs again when e triggers, but
// not when its state ends (IEEE 1800-2023 9.2.2.2.1, 15.5.3). If each trigger
// is known, the first one of a time step counts in a variable, and the block
// waits for this variable. A trigger in the block or in a function that it
// calls does not end the wait.

// CHECK-LABEL: simulation.design @counted
// CHECK: simulation.storage.decl [[#COUNT:]] in 0 : i32 design {{.*}}"__talos_event_count.0"
// CHECK-LABEL: simulation.func @block(
// CHECK-SAME: %[[SEEN:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#COUNT]]
// CHECK: simulation.event.triggered
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %{{.*}}, %[[SEEN]] edges [0, 0]
// CHECK-SAME: schedule.procedural_event_wait
// CHECK-LABEL: simulation.func @trigger(
// CHECK: %[[BEFORE:.*]] = simulation.event.triggered %[[EVENT:.*]]
// CHECK-NEXT: simulation.event.trigger %[[EVENT]]
// CHECK-NEXT: %[[AFTER:.*]] = simulation.event.triggered %[[EVENT]]
// CHECK-NEXT: %[[BEGINS:.*]] = arith.xori %[[BEFORE]], %[[AFTER]]
// CHECK-NEXT: %[[STEP:.*]] = arith.extui %[[BEGINS]] : i1 to i32
// CHECK-NEXT: %[[OLD:.*]] = simulation.ref.load %[[REF:.*]] : !simulation.ref<i32>
// CHECK-NEXT: %[[NEW:.*]] = arith.addi %[[OLD]], %[[STEP]]
// CHECK-NEXT: simulation.ref.store %[[NEW]] to %[[REF]]
!ref = !simulation.ref<i1>
module {
  simulation.design @counted {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %e = simulation.context.event %ctx[0] : !simulation.event
      %a = simulation.spawn @block(%ctx, %q, %e) : !simulation.context, !ref, !simulation.event -> !simulation.process
      %b = simulation.spawn @trigger(%ctx, %e) : !simulation.context, !simulation.event -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %t = simulation.event.triggered %e
      %w = simulation.managed.watch event %e : !simulation.event
      %o = simulation.observer.bind @resume values(%q, %w : !ref, !simulation.managed_watch) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}

// -----

// A nonblocking trigger takes effect later, so the block waits for the event.
// CHECK-LABEL: simulation.design @later
// CHECK-NOT: __talos_event_count
// CHECK: simulation.suspend.observe
!ref = !simulation.ref<i1>
module {
  simulation.design @later {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %e = simulation.context.event %ctx[0] : !simulation.event
      %a = simulation.spawn @block(%ctx, %q, %e) : !simulation.context, !ref, !simulation.event -> !simulation.process
      %b = simulation.spawn @trigger(%ctx, %e) : !simulation.context, !simulation.event -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %t = simulation.event.triggered %e
      %w = simulation.managed.watch event %e : !simulation.event
      %o = simulation.observer.bind @resume values(%q, %w : !ref, !simulation.managed_watch) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.event.trigger %e nonblocking = true
      simulation.return
    }
    simulation.func @resume(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}
