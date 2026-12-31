// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states{closed-events=true}))' | FileCheck %s

// An always_comb block that reads e[1].triggered runs again when that event
// triggers (IEEE 1800-2023 9.2.2.2.1, 15.5.3). Nothing assigns the handles of
// this array, so element 1 always has the event that @root creates for it. The
// pass declares it: a trigger of element 1 always counts, one of element 0 never
// does, and one of a computed element is compared if it begins the state.

// CHECK-LABEL: simulation.design @element
// CHECK: simulation.storage.decl [[#COUNT:]] in 0 : i32 design {{.*}}"__talos_event_count.0"
// CHECK-LABEL: simulation.func @root(
// CHECK: %[[DECLARED:.*]] = simulation.context.event %{{.*}}[0]
// CHECK: simulation.ref.store %[[DECLARED]] to
// CHECK-LABEL: simulation.func @block(
// CHECK-SAME: %[[SEEN:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#COUNT]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %{{[^,]*}}, %[[SEEN]] edges [0, 0]
// CHECK-LABEL: simulation.func @same(
// CHECK-SAME: %[[EVENT:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 0
// CHECK: %[[BEFORE:.*]] = simulation.event.triggered %[[EVENT]]
// CHECK-NEXT: simulation.event.trigger %[[EVENT]]
// CHECK-NEXT: %[[AFTER:.*]] = simulation.event.triggered %[[EVENT]]
// CHECK-NEXT: %[[BEGINS:.*]] = arith.xori %[[BEFORE]], %[[AFTER]]
// CHECK-NOT: simulation.event.equal
// CHECK: arith.extui %[[BEGINS]]
// CHECK: simulation.ref.store
// CHECK-LABEL: simulation.func @other(
// CHECK: simulation.event.trigger
// CHECK-NEXT: simulation.return
// CHECK-LABEL: simulation.func @computed(
// CHECK-SAME: %[[ONE:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 0
// CHECK: simulation.event.trigger %[[EVENT:.*]] nonblocking
// CHECK: %[[BEGINS:.*]] = arith.xori
// CHECK-NEXT: cf.cond_br %[[BEGINS]], ^[[COMPARE:.*]], ^[[REST:.*]]
// CHECK: ^[[COMPARE]]:
// CHECK-NEXT: %[[SAME:.*]] = simulation.event.equal %[[EVENT]], %[[ONE]]
// CHECK-NEXT: cf.cond_br %[[SAME]], ^[[ADD:.*]], ^
// CHECK: ^[[ADD]]:
// CHECK: simulation.ref.store %{{.*}} : i32
// CHECK: ^[[REST]]:
// CHECK-NEXT: simulation.return
!ref = !simulation.ref<i1>
!array = !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.event>>
!handle = !simulation.ref<!simulation.event>
module {
  simulation.design @element {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 1 x !simulation.event> design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.same"
    simulation.code_unit.decl 3 in 0 initial hierarchy "t.other"
    simulation.code_unit.decl 4 in 0 initial hierarchy "t.computed"
    simulation.code_unit.decl 5 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %s = simulation.context.storage %ctx[1] : !array
      %r0 = simulation.ref.subelement %s[[0]] : !array -> !handle
      %e0 = simulation.event.create
      simulation.ref.store %e0 to %r0 : !simulation.event, !handle
      %r1 = simulation.ref.subelement %s[[1]] : !array -> !handle
      %e1 = simulation.event.create
      simulation.ref.store %e1 to %r1 : !simulation.event, !handle
      %a = simulation.spawn @block(%ctx, %q, %s) : !simulation.context, !ref, !array -> !simulation.process
      %b = simulation.spawn @same(%ctx, %s) : !simulation.context, !array -> !simulation.process
      %c = simulation.spawn @other(%ctx, %s) : !simulation.context, !array -> !simulation.process
      %d = simulation.spawn @computed(%ctx, %s) : !simulation.context, !array -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %s: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %r = simulation.ref.subelement %s[[1]] : !array -> !handle
      %e = simulation.ref.load %r : !handle -> !simulation.event
      %w = simulation.managed.watch event %e : !simulation.event
      %o = simulation.observer.bind @resume values(%q, %r, %w : !ref, !handle, !simulation.managed_watch) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @same(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %r = simulation.ref.subelement %s[[1]] : !array -> !handle
      %e = simulation.ref.load %r : !handle -> !simulation.event
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @other(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %r = simulation.ref.subelement %s[[0]] : !array -> !handle
      %e = simulation.ref.load %r : !handle -> !simulation.event
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @computed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %i = arith.constant 0 : i64
      %r = simulation.ref.array_element %s[%i] : (!array, i64) -> !handle
      %e = simulation.ref.load %r : !handle -> !simulation.event
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}

// -----

// The process assigns the handle, so it can refer to any event, also to the
// declared one that the block reads.
// CHECK-LABEL: simulation.design @handle
// CHECK: simulation.storage.decl {{.*}}"__talos_event_count.0"
// CHECK-LABEL: simulation.func @block(
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @trigger(
// CHECK-SAME: %[[READ:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 0
// CHECK: simulation.event.trigger %[[EVENT:.*]] nonblocking
// CHECK: simulation.event.equal %[[EVENT]], %[[READ]]
!ref = !simulation.ref<i1>
!handle = !simulation.ref<!simulation.event>
module {
  simulation.design @handle {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !simulation.event design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %h = simulation.context.storage %ctx[1] : !handle
      %e = simulation.context.event %ctx[0] : !simulation.event
      %a = simulation.spawn @block(%ctx, %q, %e) : !simulation.context, !ref, !simulation.event -> !simulation.process
      %b = simulation.spawn @trigger(%ctx, %h, %e) : !simulation.context, !handle, !simulation.event -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %w = simulation.managed.watch event %e : !simulation.event
      %o = simulation.observer.bind @resume values(%q, %w : !ref, !simulation.managed_watch) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %h: !handle {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      simulation.ref.store %e to %h : !simulation.event, !handle
      %t = simulation.ref.load %h : !handle -> !simulation.event
      simulation.event.trigger %t nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}

// -----

// A trigger of an argument can fire any of five events. One function compares
// them for all such triggers, so that the code stays small.
// CHECK-LABEL: simulation.design @many
// CHECK-LABEL: simulation.func @trigger(
// CHECK-SAME: %[[CTX:[^ ]*]]: !simulation.context
// CHECK-SAME: %[[EVENT:[^ ]*]]: !simulation.event
// CHECK-COUNT-2: simulation.call @[[COMPARE:__talos_count_event_trigger]](%[[CTX]], %[[EVENT]])
// CHECK-LABEL: simulation.func private @__talos_count_event_trigger(
// CHECK-SAME: %[[ANY:[^ ]*]]: !simulation.event {simulation.capture_kind = 1 : i32}
// CHECK-COUNT-5: simulation.event.equal %[[ANY]],
// CHECK-NOT: simulation.event.equal
!c = !simulation.context
!e = !simulation.event
!w = !simulation.managed_watch
module {
  simulation.design @many {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 function hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %e = simulation.context.event %ctx[0] : !e
      %p = simulation.spawn @block(%ctx, %e) : !c, !e -> !simulation.process
      simulation.call @trigger(%ctx, %e) : (!c, !e) -> ()
      simulation.return
    }
    simulation.func @block(%ctx: !c {simulation.capture_kind = 0 : i32}, %e0: !e {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %e1 = simulation.context.event %ctx[1] : !e
      %e2 = simulation.context.event %ctx[2] : !e
      %e3 = simulation.context.event %ctx[3] : !e
      %e4 = simulation.context.event %ctx[4] : !e
      %w0 = simulation.managed.watch event %e0 : !e
      %w1 = simulation.managed.watch event %e1 : !e
      %w2 = simulation.managed.watch event %e2 : !e
      %w3 = simulation.managed.watch event %e3 : !e
      %w4 = simulation.managed.watch event %e4 : !e
      %o = simulation.observer.bind @resume values(%w0, %w1, %w2, %w3, %w4 : !w, !w, !w, !w, !w) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !c {simulation.capture_kind = 0 : i32}, %e: !e {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.event.trigger %e nonblocking = false
      simulation.event.trigger %e nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}
