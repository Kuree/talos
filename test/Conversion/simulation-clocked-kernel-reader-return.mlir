// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Both initial readers of q must return before the store can be direct.
// A suspension at #0 is still before the NBA region. The reader of r loops,
// so r always stays queued (IEEE 1800-2023 4.4.2.3, 4.4.2.4, 9.2.1). The
// kernel exists for u, which only the writer reads. It counts the returned
// readers once per activation for q, s and t.
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module {
  simulation.design @readers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "writer"
    simulation.code_unit.decl 4 in 0 initial hierarchy "early"
    simulation.code_unit.decl 5 in 0 initial hierarchy "late"
    simulation.code_unit.decl 6 in 0 initial hierarchy "loop"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %r = simulation.context.storage %ctx[2] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %t = simulation.context.storage %ctx[4] : !ref
      %u = simulation.context.storage %ctx[5] : !ref
      %p0 = simulation.spawn @clock(%ctx, %c) : !ctx, !ref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %c, %q, %r, %s, %t, %u)
          : !ctx, !ref, !ref, !ref, !ref, !ref, !ref -> !simulation.process
      %p2 = simulation.spawn @early(%ctx) : !ctx -> !simulation.process
      %p3 = simulation.spawn @late(%ctx) : !ctx -> !simulation.process
      %p4 = simulation.spawn @loop(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %half = simulation.time.constant 5
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %c : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %c : i1, !ref
      cf.br ^wait
    }
    simulation.func private @writer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %c: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %q: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %s: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %t: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %u: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !ref
    ^body:
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !ref) -> ()
      simulation.nba.enqueue %one to %r : (i1, !ref) -> ()
      simulation.nba.enqueue %one to %s : (i1, !ref) -> ()
      simulation.nba.enqueue %one to %t : (i1, !ref) -> ()
      %old = simulation.ref.load %u : !ref -> i1
      %next = arith.xori %old, %one : i1
      simulation.nba.enqueue %next to %u : (i1, !ref) -> ()
      cf.br ^wait
    }
    // CHECK-LABEL: simulation.func private @early(
    // CHECK-COUNT-3: simulation.ref.load
    // CHECK-NEXT: %[[A:.*]] = simulation.context.storage %arg0[[[FIRST:[0-9]+]]] : !simulation.ref<i32>
    // CHECK-NEXT: %[[COUNT:.*]] = simulation.ref.load %[[A]]
    // CHECK-NEXT: %[[ONE:.*]] = arith.constant 1 : i32
    // CHECK-NEXT: %[[NEXT:.*]] = arith.addi %[[COUNT]], %[[ONE]]
    // CHECK-NEXT: simulation.ref.store %[[NEXT]] to %[[A]]
    // CHECK-NEXT: simulation.return
    simulation.func private @early(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      simulation.suspend.edge posedge %c to ^delay : !ref
    ^delay:
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^read
    ^read:
      %q = simulation.context.storage %ctx[1] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %t = simulation.context.storage %ctx[4] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      %w = simulation.ref.load %s : !ref -> i1
      %x = simulation.ref.load %t : !ref -> i1
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @late(
    // CHECK-COUNT-3: simulation.ref.load
    // CHECK-NEXT: %[[B:.*]] = simulation.context.storage %arg0[[[FIRST]]] : !simulation.ref<i32>
    // CHECK-NEXT: %[[COUNT:.*]] = simulation.ref.load %[[B]]
    // CHECK-NEXT: %[[ONE:.*]] = arith.constant 1 : i32
    // CHECK-NEXT: %[[NEXT:.*]] = arith.addi %[[COUNT]], %[[ONE]]
    // CHECK-NEXT: simulation.ref.store %[[NEXT]] to %[[B]]
    // CHECK-NEXT: simulation.return
    simulation.func private @late(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      simulation.suspend.edge posedge %c to ^next : !ref
    ^next:
      simulation.suspend.edge posedge %c to ^delay : !ref
    ^delay:
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^read
    ^read:
      %q = simulation.context.storage %ctx[1] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %t = simulation.context.storage %ctx[4] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      %w = simulation.ref.load %s : !ref -> i1
      %x = simulation.ref.load %t : !ref -> i1
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @loop(
    // CHECK-NOT: simulation.ref.store
    simulation.func private @loop(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^delay : !ref
    ^delay:
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^read
    ^read:
      %r = simulation.context.storage %ctx[2] : !ref
      %v = simulation.ref.load %r : !ref -> i1
      cf.cond_br %v, ^done, ^wait
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @__talos_clocked_
    // CHECK: %[[X:.*]] = simulation.context.storage %arg0[[[FIRST]]]
    // CHECK-NEXT: %[[RETURNED:.*]] = simulation.ref.load %[[X]]
    // CHECK-NEXT: %[[TWO:.*]] = arith.constant 2 : i32
    // CHECK-NEXT: %[[BOTH:.*]] = arith.cmpi eq, %[[RETURNED]], %[[TWO]]
    // CHECK: cf.cond_br %[[BOTH]], ^[[DIRECT:bb[0-9]+]], ^[[QUEUE:bb[0-9]+]]
    // CHECK-NEXT: ^[[QUEUE]]:
    // CHECK-NEXT: simulation.nba.enqueue %{{.*}} to %arg2
    // CHECK-NEXT: cf.br ^[[MERGE:bb[0-9]+]]
    // CHECK-NEXT: ^[[DIRECT]]:
    // CHECK-NEXT: simulation.ref.store %{{.*}} to %arg2
    // CHECK-NEXT: cf.br ^[[MERGE]]
    // CHECK-NEXT: ^[[MERGE]]:
    // CHECK-NEXT: simulation.nba.enqueue %{{.*}} to %arg3
    // CHECK-NEXT: cf.cond_br %[[BOTH]], ^{{bb[0-9]+}}, ^{{bb[0-9]+}}
    // CHECK: simulation.nba.enqueue %{{.*}} to %arg4
    // CHECK: simulation.ref.store %{{.*}} to %arg4
    // CHECK: cf.cond_br %[[BOTH]], ^{{bb[0-9]+}}, ^{{bb[0-9]+}}
    // CHECK: simulation.nba.enqueue %{{.*}} to %arg5
    // CHECK: simulation.ref.store %{{.*}} to %arg5
    // CHECK: simulation.ref.store %{{.*}} to %arg6
    // CHECK-NOT: simulation.ref.store
  }
}
