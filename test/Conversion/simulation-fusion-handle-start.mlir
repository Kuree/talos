// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(\
// RUN:   talos-sim-build-compute-graph{vpi=read},\
// RUN:   schedule-plan-combinational-statements{component-sections=true},\
// RUN:   talos-sim-materialize-compute-fusion,\
// RUN:   talos-sim-build-compute-graph{vpi=read},\
// RUN:   talos-sim-verify-compute-graph))' | FileCheck %s

// The initial procedure saves the end of a chain of two connections.
// It selects an event only after a delay, so neither connection can
// wait for always_comb to run (4.7, 4.9.1, 9.2.2.2, 15.5.5.1).
!ctx = !simulation.context
!proc = !simulation.process
!int = !simulation.ref<i32>
!array = !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.event>>
!ref = !simulation.ref<!simulation.event>
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !simulation.unpacked_array<0 : 1 x
        !simulation.event> design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "assign"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "copy"
    simulation.code_unit.decl 4 in 0 initial hierarchy "save"

    // CHECK-LABEL: simulation.func @root
    // CHECK: simulation.spawn @assign
    // CHECK-NEXT: simulation.spawn @copy
    // CHECK-NEXT: simulation.spawn @save
    // CHECK-NEXT: simulation.spawn @__talos_region_kernel_
    // CHECK-NEXT: simulation.return
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> {
      %i = simulation.spawn @assign(%ctx) : !ctx -> !proc
      %j = simulation.spawn @copy(%ctx) : !ctx -> !proc
      %s = simulation.spawn @save(%ctx) : !ctx -> !proc
      %c = simulation.spawn @comb(%ctx) : !ctx -> !proc
      simulation.return
    }

    // CHECK-LABEL: simulation.func @assign
    // CHECK: simulation.ref.store
    // CHECK-NEXT: simulation.return
    simulation.func @assign(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !int
      %ix = simulation.context.storage %ctx[1] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %a : !int -> i32
      %one = arith.constant 1 : i32
      %sum = arith.addi %v, %one : i32
      simulation.ref.store %sum to %ix : i32, !int
      simulation.suspend.change %a to ^body : !int
    }
    // CHECK-LABEL: simulation.func @copy
    // CHECK: simulation.ref.store
    // CHECK-NEXT: simulation.return
    simulation.func @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %ix = simulation.context.storage %ctx[1] : !int
      %j = simulation.context.storage %ctx[5] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %ix : !int -> i32
      simulation.ref.store %v to %j : i32, !int
      simulation.suspend.change %ix to ^body : !int
    }
    simulation.func @comb(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %ix = simulation.context.storage %ctx[5] : !int
      %x = simulation.context.storage %ctx[2] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %ix : !int -> i32
      simulation.ref.store %v to %x : i32, !int
      simulation.suspend.change %ix to ^body : !int
    }
    simulation.func @save(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %j = simulation.context.storage %ctx[5] : !int
      %out = simulation.context.storage %ctx[4] : !int
      %v = simulation.ref.load %j : !int -> i32
      simulation.ref.store %v to %out : i32, !int
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^wait
    ^wait:
      %z = simulation.context.storage %ctx[3] : !array
      %index = simulation.context.storage %ctx[4] : !int
      %i = simulation.ref.load %index : !int -> i32
      %r = simulation.ref.array_element %z[%i] : (!array, i32) -> !ref
      %e = simulation.ref.load %r : !ref -> !simulation.event
      simulation.suspend.event %e to ^done
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @__talos_region_kernel_
    // CHECK-SAME: entry_kind = 7
    // CHECK-SAME: schedule.starts_without_waiting
    // CHECK: simulation.ref.store
    // CHECK: simulation.ref.store
    // CHECK: simulation.ref.store
    // CHECK: simulation.suspend.any
  }
}
