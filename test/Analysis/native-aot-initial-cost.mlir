// RUN: talos-opt %s -o /dev/null --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' 2>&1 | FileCheck %s

// The initial waiter stays in Active to read before the NBA. Its one-time
// setup (9.2.1) does not outweigh the repeated clock and update (9.2.2).
// CHECK: native-aot eligible=true fully=false selected=true periodic=true
// CHECK: reason initial signal waiter requires Active ordering
!ctx = !simulation.context
!bit = !simulation.ref<i1>
module attributes {schedule.native_scheduler = 0 : i32} {
  simulation.design @startup {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "test"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.spawn @clock(%ctx, %clk) : !ctx, !bit -> !simulation.process
      %b = simulation.spawn @test(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func @test(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %out = simulation.context.storage %ctx[1] : !bit
      %one = arith.constant true
      %delay = simulation.time.constant 2
      simulation.suspend.delay %delay to ^start
    ^start:
      simulation.nba.enqueue %one to %out : (i1, !bit) -> ()
      simulation.suspend.edge posedge %clk to ^sample : !bit
    ^sample:
      %v = simulation.ref.load %out : !bit -> i1
      simulation.nba.enqueue %v to %out : (i1, !bit) -> ()
      simulation.return
    }
  }
}
