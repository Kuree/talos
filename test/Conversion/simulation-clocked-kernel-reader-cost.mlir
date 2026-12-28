// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true},talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// One register does not pay for a kernel that exists only to test whether the
// two readers have returned. Its assignment stays queued in the process, as
// before, and the readers count nothing (IEEE 1800-2023 4.4.2.4, 10.4.2).
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.func private @clock(
// CHECK: simulation.ref.store
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: @__talos_clocked_
// CHECK: simulation.func private @writer(
// CHECK-NOT: simulation.ref.store
// CHECK: simulation.nba.enqueue
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: @__talos_clocked_
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module {
  simulation.design @readers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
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
      %p0 = simulation.spawn @clock(%ctx, %c) : !ctx, !ref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %c, %q, %r) : !ctx, !ref, !ref, !ref -> !simulation.process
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
        %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %c to ^body : !ref
    ^body:
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !ref) -> ()
      simulation.nba.enqueue %one to %r : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @early(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %c = simulation.context.storage %ctx[0] : !ref
      simulation.suspend.edge posedge %c to ^delay : !ref
    ^delay:
      %zero = simulation.time.constant 0
      simulation.suspend.delay %zero to ^read
    ^read:
      %q = simulation.context.storage %ctx[1] : !ref
      %v = simulation.ref.load %q : !ref -> i1
      simulation.return
    }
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
      %v = simulation.ref.load %q : !ref -> i1
      simulation.return
    }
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
  }
}
