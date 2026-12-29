// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states))' | FileCheck %s

// IEEE 1800-2023 10.3, 15.5.3: assignments that read the triggered state of an
// event and a signal get the state from one hidden bit, which a process of its
// own keeps. A reader of the event alone keeps its direct wait. A watcher
// of a variable follows both the binding and the bound event. A blocking
// trigger refreshes the state before the triggering process continues.

// CHECK: simulation.storage.decl [[#BOUND:]] in 0 : i1 design hierarchy "__talos_event_triggered.storage.2"
// CHECK: simulation.storage.decl [[#BIT:]] in 0 : i1 design hierarchy "__talos_event_triggered.0"
// CHECK-NOT: simulation.storage.decl {{.*}} "__talos_event_triggered

// CHECK-LABEL: simulation.func @root(
// CHECK: spawn @alone
// CHECK: %[[STATE:.*]] = simulation.context.storage %{{.*}}[[[#BIT]]]
// CHECK-NEXT: spawn @__talos_event_triggered.0(%{{.*}}, %{{.*}}, %[[STATE]])
// CHECK: spawn @masked(%{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{[0-9]+}})
// CHECK-NOT: spawn @__talos_event_triggered
// CHECK: spawn @second(%{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %{{[0-9]+}})
// CHECK: spawn @__talos_event_triggered.storage.2
// CHECK: spawn @unnamed
// CHECK: spawn @triggers(%{{.*}}, %{{.*}}, %{{.*}}, %{{[0-9]+}})

// CHECK-LABEL: simulation.func @alone(
// CHECK: simulation.event.triggered
// CHECK: simulation.managed.watch event

// CHECK-LABEL: simulation.func @masked(
// CHECK-SAME: %[[SIGNAL:[^:]*]]: !simulation.ref<i1> {{{[^}]*}}simulation.descriptor_id = 0
// CHECK-SAME: %[[MASKED:[^:]*]]: !simulation.ref<i1> {{{[^}]*}}simulation.descriptor_id = [[#BIT]]
// CHECK-NOT: simulation.event.triggered
// CHECK: simulation.ref.load %[[MASKED]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %[[SIGNAL]], %[[MASKED]] edges [0, 0]

// CHECK-LABEL: simulation.func @second(
// CHECK-NOT: simulation.event.triggered
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any

// CHECK-LABEL: simulation.func @unnamed(
// CHECK-SAME: %[[Q:[^:]*]]: !simulation.ref<i1> {{{[^}]*}}simulation.descriptor_id = 0
// CHECK-SAME: %[[VALUE:[^:]*]]: !simulation.ref<i1> {{{[^}]*}}simulation.descriptor_id = [[#BOUND]]
// CHECK-NOT: simulation.event.triggered
// CHECK: simulation.ref.load %[[VALUE]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %[[Q]], %[[VALUE]] edges [0, 0]

// CHECK-LABEL: simulation.func @triggers(
// CHECK-SAME: %[[SET:[^:]*]]: !simulation.ref<i1> {{{[^}]*}}simulation.descriptor_id = [[#BIT]]
// CHECK: simulation.event.trigger %{{.*}} nonblocking = false
// CHECK-NEXT: %[[TRUE:.*]] = arith.constant true
// CHECK-NEXT: simulation.ref.store %[[TRUE]] to %[[SET]]
// CHECK-NEXT: %[[CURRENT:.*]] = simulation.ref.load
// CHECK-NEXT: %[[LEVEL:.*]] = simulation.event.triggered %[[CURRENT]]
// CHECK-NEXT: simulation.ref.store %[[LEVEL]] to
// CHECK-NEXT: simulation.event.trigger %{{.*}} nonblocking = true
// CHECK-NEXT: %[[OTHER:.*]] = simulation.ref.load
// CHECK-NEXT: simulation.event.trigger %[[OTHER]] nonblocking = false
// CHECK-NEXT: %[[NAMED:.*]] = simulation.context.event %{{.*}}[0]
// CHECK-NEXT: %[[AGAIN:.*]] = simulation.event.triggered %[[NAMED]]
// CHECK-NEXT: simulation.ref.store %[[AGAIN]] to %[[SET]]
// CHECK-NEXT: %[[BINDING:.*]] = simulation.ref.load
// CHECK-NEXT: %[[REFRESH:.*]] = simulation.event.triggered %[[BINDING]]
// CHECK-NEXT: simulation.ref.store %[[REFRESH]] to
// CHECK-NEXT: simulation.return

// CHECK-LABEL: simulation.func private @__talos_event_triggered.0(
// CHECK: ^[[LOOP:bb[0-9]+]]:
// CHECK: %[[NOW:.*]] = simulation.event.triggered
// CHECK-NEXT: simulation.ref.store %[[NOW]] to
// CHECK-NEXT: %[[WATCH:.*]] = simulation.managed.watch event
// CHECK-NEXT: simulation.suspend.change %[[WATCH]] to ^[[LOOP]]

// CHECK-LABEL: simulation.func private @__talos_event_triggered.storage.2(
// CHECK: %[[HANDLE:.*]] = simulation.ref.load %[[REF:[a-z0-9]+]]
// CHECK-NEXT: %[[HIGH:.*]] = simulation.event.triggered %[[HANDLE]]
// CHECK-NEXT: simulation.ref.store %[[HIGH]] to
// CHECK-NEXT: %[[TOKEN:.*]] = simulation.managed.watch event %[[HANDLE]]
// CHECK-NEXT: simulation.suspend.any %[[REF]], %[[TOKEN]] edges [0, 0]

module {
  simulation.design @design {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "alone"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "masked"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "second"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "unnamed"
    simulation.code_unit.decl 6 in 0 initial hierarchy "triggers"
    simulation.storage.decl 0 in 0 : i1 design hierarchy "q"
    simulation.storage.decl 1 in 0 : i1 design hierarchy "y"
    simulation.storage.decl 2 in 0 : !simulation.event design hierarchy "handle"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %handle = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.event>
      %e = simulation.context.event %ctx[0] : !simulation.event
      %a = simulation.spawn @alone(%ctx, %e, %y) : !simulation.context, !simulation.event, !simulation.ref<i1> -> !simulation.process
      %b = simulation.spawn @masked(%ctx, %e, %q, %y) : !simulation.context, !simulation.event, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %c = simulation.spawn @second(%ctx, %e, %q, %y) : !simulation.context, !simulation.event, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %d = simulation.spawn @unnamed(%ctx, %handle, %q, %y) : !simulation.context, !simulation.ref<!simulation.event>, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %f = simulation.spawn @triggers(%ctx, %e, %handle) : !simulation.context, !simulation.event, !simulation.ref<!simulation.event> -> !simulation.process
      simulation.return
    }
    simulation.func @alone(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^loop
    ^loop:
      %t = simulation.event.triggered %e
      simulation.ref.store %t to %y : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.change %w to ^loop : !simulation.managed_watch
    }
    simulation.func @masked(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^loop
    ^loop:
      %t = simulation.event.triggered %e
      %m = simulation.ref.load %q : !simulation.ref<i1> -> i1
      %v = arith.andi %t, %m : i1
      simulation.ref.store %v to %y : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.any %q, %w edges [0, 0] to ^loop : !simulation.ref<i1>, !simulation.managed_watch
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}, %q: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^loop
    ^loop:
      %t = simulation.event.triggered %e
      %m = simulation.ref.load %q : !simulation.ref<i1> -> i1
      %v = arith.ori %t, %m : i1
      simulation.ref.store %v to %y : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.any %w, %q edges [0, 0] to ^loop : !simulation.managed_watch, !simulation.ref<i1>
    }
    simulation.func @unnamed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %handle: !simulation.ref<!simulation.event> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %q: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^loop
    ^loop:
      %e = simulation.ref.load %handle : !simulation.ref<!simulation.event> -> !simulation.event
      %t = simulation.event.triggered %e
      %m = simulation.ref.load %q : !simulation.ref<i1> -> i1
      %v = arith.andi %t, %m : i1
      simulation.ref.store %v to %y : i1, !simulation.ref<i1>
      %w = simulation.managed.watch event %e : !simulation.event
      simulation.suspend.any %handle, %q, %w edges [0, 0, 0] to ^loop : !simulation.ref<!simulation.event>, !simulation.ref<i1>, !simulation.managed_watch
    }
    simulation.func @triggers(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %e: !simulation.event {simulation.capture_kind = 6 : i32, simulation.descriptor_id = 0 : i64}, %handle: !simulation.ref<!simulation.event> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.event.trigger %e nonblocking = false
      simulation.event.trigger %e nonblocking = true
      %other = simulation.ref.load %handle : !simulation.ref<!simulation.event> -> !simulation.event
      simulation.event.trigger %other nonblocking = false
      simulation.return
    }
  }
}
