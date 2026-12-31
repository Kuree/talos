// RUN: talos-opt %s -o /dev/null --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' 2>&1 | FileCheck %s

// An assign in an initial block can keep affecting the clock loop long
// after the block set up the assignment (4.9.2, 10.6.1).
// CHECK: native-aot eligible=true fully=false selected=false periodic=true
!ctx = !simulation.context
!bit = !simulation.ref<i1>
module attributes {schedule.native_scheduler = 0 : i32} {
  simulation.design @held {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "tick"
    simulation.code_unit.decl 3 in 0 initial hierarchy "start"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.spawn @tick(%ctx, %clk) : !ctx, !bit -> !simulation.process
      %b = simulation.spawn @start(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func private @tick(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %t = simulation.time.constant 1
      simulation.suspend.delay %t to ^toggle
    ^toggle:
      %c = simulation.ref.load %clk : !bit -> i1
      %one = arith.constant true
      %inv = arith.xori %c, %one : i1
      simulation.ref.store %inv to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func @start(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %d = simulation.context.storage %ctx[1] : !bit
      %one = arith.constant true
      %c = simulation.ref.load %clk : !bit -> i1
      %inv = arith.xori %c, %one : i1
      simulation.override %d = %one assign true : !bit, i1
      simulation.ref.store %inv to %d : i1, !bit
      %t = simulation.time.constant 5
      simulation.suspend.delay %t to ^observe
    ^observe:
      %v = simulation.ref.load %d : !bit -> i1
      simulation.nba.enqueue %v to %d : (i1, !bit) -> ()
      simulation.suspend.edge posedge %clk to ^end : !bit
    ^end:
      simulation.return
    }
  }
}
