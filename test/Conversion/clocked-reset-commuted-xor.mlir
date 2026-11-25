// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels{defer=true}))' | FileCheck %s
//
// A negedge control tests !r and captures zero in the NBA region. XOR is
// commutative: writing the constant first must retain active-low evidence.
// CHECK-LABEL: simulation.design @two_state
// CHECK-SAME: schedule.eval.nba_reset_roots = array<i64: 3, 1, 1024>
!b = i1
!r = !simulation.ref<!b>
simulation.design @two_state {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !b design
  simulation.storage.decl 1 in 0 : !b design
  simulation.storage.decl 2 in 0 : !b design
  simulation.storage.decl 3 in 0 : !b design
  simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
  simulation.code_unit.decl 2 in 0 always hierarchy "clock"
  simulation.code_unit.decl 3 in 0 always_ff hierarchy "first"
  simulation.code_unit.decl 4 in 0 always_ff hierarchy "second"
  simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
    %clk = simulation.context.storage %ctx[0] : !r
    %q0 = simulation.context.storage %ctx[1] : !r
    %q1 = simulation.context.storage %ctx[2] : !r
    %rst = simulation.context.storage %ctx[3] : !r
    %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !r -> !simulation.process
    %p1 = simulation.spawn @first(%ctx, %clk, %rst, %q0) : !simulation.context, !r, !r, !r -> !simulation.process
    %p2 = simulation.spawn @second(%ctx, %clk, %rst, %q1) : !simulation.context, !r, !r, !r -> !simulation.process
    simulation.return
  }
  simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) attributes {entry_kind = 3 : i32, code_unit_id = 2 : i64} {
    %d = simulation.time.constant 5
    simulation.suspend.delay %d to ^toggle
  ^toggle:
    %v = simulation.ref.load %clk : !r -> !b
    %one = arith.constant true
    %n = arith.xori %v, %one : i1
    simulation.ref.store %n to %clk : !b, !r
    simulation.suspend.delay %d to ^toggle
  }
  simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %q: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) attributes {entry_kind = 5 : i32, code_unit_id = 3 : i64} {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %clk, %rst edges [1, 2] to ^body : !r, !r
  ^body:
    %reset = simulation.ref.load %rst : !r -> !b
    %one = arith.constant true
    %asserted = arith.xori %one, %reset : i1
    cf.cond_br %asserted, ^reset, ^update
  ^reset:
    %zero = arith.constant false
    simulation.nba.enqueue %zero to %q : (!b, !r) -> ()
    cf.br ^wait
  ^update:
    %old = simulation.ref.load %q : !r -> !b
    %next = arith.xori %old, %one : i1
    simulation.nba.enqueue %next to %q : (!b, !r) -> ()
    cf.br ^wait
  }
  simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %rst: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %q: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) attributes {entry_kind = 5 : i32, code_unit_id = 4 : i64} {
    cf.br ^wait
  ^wait:
    simulation.suspend.any %rst, %clk edges [2, 1] to ^body : !r, !r
  ^body:
    %reset = simulation.ref.load %rst : !r -> !b
    %one = arith.constant true
    %asserted = arith.xori %one, %reset : i1
    cf.cond_br %asserted, ^reset, ^update
  ^reset:
    %zero = arith.constant false
    simulation.nba.enqueue %zero to %q : (!b, !r) -> ()
    cf.br ^wait
  ^update:
    %old = simulation.ref.load %q : !r -> !b
    %next = arith.xori %old, %one : i1
    simulation.nba.enqueue %next to %q : (!b, !r) -> ()
    cf.br ^wait
  }
}
