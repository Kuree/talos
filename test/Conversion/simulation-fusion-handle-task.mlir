// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(\
// RUN:   talos-sim-build-compute-graph{vpi=read},\
// RUN:   schedule-plan-combinational-statements{component-sections=true},\
// RUN:   talos-sim-materialize-compute-fusion))' | FileCheck %s

// Only the task reads ix, through its reference argument, and keeps the
// value. The assignment must run before the initial procedure that calls
// the task (4.7, 4.9.1, 13.5.2).
!ctx = !simulation.context
!proc = !simulation.process
!int = !simulation.ref<i32>
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !simulation.event design
    simulation.storage.decl 4 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "assign"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 3 in 0 initial hierarchy "caller"
    simulation.code_unit.decl 4 in 0 task hierarchy "save"

    // CHECK-LABEL: simulation.func @root
    // CHECK: simulation.spawn @assign
    // CHECK-NEXT: simulation.spawn @caller
    // CHECK-NEXT: simulation.spawn @__talos_region_kernel_
    // CHECK-NEXT: simulation.return
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32}> {
      %i = simulation.spawn @assign(%ctx) : !ctx -> !proc
      %s = simulation.spawn @caller(%ctx) : !ctx -> !proc
      %c = simulation.spawn @comb(%ctx) : !ctx -> !proc
      simulation.return
    }
    simulation.func @assign(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !int
      %ix = simulation.context.storage %ctx[1] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %a : !int -> i32
      simulation.ref.store %v to %ix : i32, !int
      simulation.suspend.change %a to ^body : !int
    }
    simulation.func @comb(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %ix = simulation.context.storage %ctx[1] : !int
      %x = simulation.context.storage %ctx[2] : !int
      cf.br ^body
    ^body:
      %v = simulation.ref.load %ix : !int -> i32
      simulation.ref.store %v to %x : i32, !int
      simulation.suspend.change %ix to ^body : !int
    }
    simulation.func @caller(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %ix = simulation.context.storage %ctx[1] : !int
      simulation.task.call @save(%ctx, %ix) arguments 2 to ^done : !ctx, !int
    ^done:
      simulation.return
    }
    simulation.func @save(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %ix: !int {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 4 : i64}> {
      %out = simulation.context.storage %ctx[4] : !int
      %v = simulation.ref.load %ix : !int -> i32
      simulation.ref.store %v to %out : i32, !int
      simulation.return
    }
  }
}
