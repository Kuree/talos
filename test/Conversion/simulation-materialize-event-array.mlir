// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states{closed-events}))' | FileCheck %s --check-prefix=QUIET

// Only the selected element needs a watch for a constant subscript. A
// variable subscript needs one loop, even when a pure function takes the
// result (10.3, 15.5.3). In a closed design without a trigger both read 0.

// CHECK-LABEL: simulation.func @selected
// CHECK-NOT: simulation.event.triggered
// CHECK: simulation.call @pass
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any

// CHECK-LABEL: simulation.func private @__talos_event_triggered.storage.0
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.ref.subelement %{{.*}}{{\[\[2\]\]}}
// CHECK: simulation.managed.watch event
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func private @__talos_event_triggered.storage.1
// CHECK: simulation.observer.reads_begin
// CHECK: simulation.ref.array_element
// CHECK: simulation.managed.watch event
// CHECK: simulation.observer.managed_read
// CHECK: cf.cond_br
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any

// QUIET-NOT: simulation.event.triggered
// QUIET-NOT: simulation.managed.watch
// QUIET-NOT: __talos_event_triggered
// QUIET: simulation.func @selected
// QUIET: arith.constant false
// QUIET: %[[LOW:.*]] = arith.constant false
// QUIET-NEXT: simulation.call @pass(%{{.*}}, %[[LOW]])
// QUIET-NOT: simulation.managed.watch
// QUIET-NOT: __talos_event_triggered

!bank = !simulation.ref<!simulation.unpacked_array<0 : 3 x !simulation.event>>
!cell = !simulation.ref<!simulation.event>
module {
  simulation.design @design {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 3 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 1 in 0 continuous hierarchy "selected"
    simulation.code_unit.decl 2 in 0 function hierarchy "pass"
    simulation.storage.decl 0 in 0 : !simulation.unpacked_array<0 : 3 x !simulation.event> design hierarchy "a"
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 3 x !simulation.event> design hierarchy "b"
    simulation.storage.decl 2 in 0 : i32 design hierarchy "index"
    simulation.storage.decl 3 in 0 : i1 design hierarchy "out"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 3 : i64}> {
      %a = simulation.context.storage %c[0] : !bank
      %b = simulation.context.storage %c[1] : !bank
      %i = simulation.context.storage %c[2] : !simulation.ref<i32>
      %y = simulation.context.storage %c[3] : !simulation.ref<i1>
      %p = simulation.spawn @selected(%c, %a, %b, %i, %y) : !simulation.context, !bank, !bank, !simulation.ref<i32>, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func @pass(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %v: i1 {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.return %v : i1
    }
    simulation.func @selected(%c: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !bank {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !bank {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %i: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %y: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      cf.br ^loop
    ^loop:
      %index = simulation.ref.load %i : !simulation.ref<i32> -> i32
      %x = simulation.ref.subelement %a[[2]] : !bank -> !cell
      %z = simulation.ref.array_element %b[%index] : (!bank, i32) -> !cell
      %one = simulation.ref.load %x : !cell -> !simulation.event
      %two = simulation.ref.load %z : !cell -> !simulation.event
      %f = simulation.event.triggered %one
      %d = simulation.event.triggered %two
      %v = simulation.call @pass(%c, %d) : (!simulation.context, i1) -> i1
      %out = arith.ori %f, %v : i1
      simulation.ref.store %out to %y : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %one : !simulation.event
      %u = simulation.managed.watch event %two : !simulation.event
      simulation.suspend.any %i, %x, %b, %w, %u edges [0, 0, 0, 0, 0] to ^loop : !simulation.ref<i32>, !cell, !bank, !simulation.managed_watch, !simulation.managed_watch
    }
  }
}
