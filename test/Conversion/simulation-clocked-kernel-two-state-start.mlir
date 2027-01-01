// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(\
// RUN:   talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels))' \
// RUN:   | FileCheck %s

// A two-state clock starts with a plain integer constant. The value 0
// makes no posedge at time zero and the value 1 can (9.4.2, Table 9-2).
!ref = !simulation.ref<i1>
!proc = !simulation.process
!ctx = !simulation.context

// CHECK-LABEL: simulation.design @starts_low
// CHECK: simulation.func private @__talos_clocked_
// CHECK-SAME: schedule.clocked_after_time_zero
// CHECK: simulation.suspend.edge posedge
module attributes {schedule.native_scheduler = 1 : i32} {
  simulation.design @starts_low {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "set_q"
    simulation.code_unit.decl 4 in 0 always_ff hierarchy "set_r"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @clock(%ctx) : !ctx -> !proc
      %p1 = simulation.spawn @set_q(%ctx) : !ctx -> !proc
      %p2 = simulation.spawn @set_r(%ctx) : !ctx -> !proc
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %delay = simulation.time.constant 5
      %one = arith.constant true
      %zero = arith.constant false
      simulation.nba.enqueue %zero to %clk : (i1, !ref) -> ()
      cf.br ^low
    ^low:
      simulation.suspend.delay %delay to ^rise
    ^rise:
      simulation.nba.enqueue %one to %clk : (i1, !ref) -> ()
      simulation.suspend.delay %delay to ^fall
    ^fall:
      simulation.nba.enqueue %zero to %clk : (i1, !ref) -> ()
      cf.br ^low
    }
    simulation.func private @set_q(
        %ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %d = simulation.context.storage %ctx[1] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %d : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @set_r(
        %ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      %r = simulation.context.storage %ctx[3] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %q : !ref -> i1
      simulation.nba.enqueue %v to %r : (i1, !ref) -> ()
      cf.br ^wait
    }
  }
}

// -----

!ref = !simulation.ref<i1>
!proc = !simulation.process
!ctx = !simulation.context

// CHECK-LABEL: simulation.design @starts_high
// CHECK: simulation.func private @__talos_clocked_
// CHECK-NOT: schedule.clocked_after_time_zero
// CHECK: simulation.suspend.edge posedge
module attributes {schedule.native_scheduler = 1 : i32} {
  simulation.design @starts_high {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "set_q"
    simulation.code_unit.decl 4 in 0 always_ff hierarchy "set_r"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @clock(%ctx) : !ctx -> !proc
      %p1 = simulation.spawn @set_q(%ctx) : !ctx -> !proc
      %p2 = simulation.spawn @set_r(%ctx) : !ctx -> !proc
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %delay = simulation.time.constant 5
      %one = arith.constant true
      %zero = arith.constant false
      simulation.nba.enqueue %one to %clk : (i1, !ref) -> ()
      cf.br ^low
    ^low:
      simulation.suspend.delay %delay to ^rise
    ^rise:
      simulation.nba.enqueue %one to %clk : (i1, !ref) -> ()
      simulation.suspend.delay %delay to ^fall
    ^fall:
      simulation.nba.enqueue %zero to %clk : (i1, !ref) -> ()
      cf.br ^low
    }
    simulation.func private @set_q(
        %ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %d = simulation.context.storage %ctx[1] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %d : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @set_r(
        %ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[2] : !ref
      %r = simulation.context.storage %ctx[3] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %q : !ref -> i1
      simulation.nba.enqueue %v to %r : (i1, !ref) -> ()
      cf.br ^wait
    }
  }
}
