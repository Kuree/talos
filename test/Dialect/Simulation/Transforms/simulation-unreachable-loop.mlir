// RUN: talos-opt %s --schedule-promote-eval-storage | FileCheck %s --check-prefix=LIVE
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-unroll-bounded-loops)))' | FileCheck %s --check-prefix=UNROLL

// The first loop is reachable only through the untaken edge. The second
// supplies a real unrolling candidate, whose baseline includes both loops.
// LIVE-LABEL: simulation.func @loops(
// LIVE-NOT: arith.cmpi slt
// LIVE: arith.cmpi ult
// LIVE: arith.addi
// LIVE: simulation.return
// UNROLL-LABEL: simulation.func @loops(
// UNROLL: %[[TWO:.*]] = arith.constant 2 : i32
// UNROLL-NOT: cf.
// UNROLL: simulation.return %[[TWO]] : i32
module {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "loops"
    simulation.func @loops(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i32 {simulation.capture_kind = 1 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> attributes {schedule.eval.borrowed_captures} {
      %zero = arith.constant 0 : i32
      %never = arith.constant false
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      %slot = simulation.ref.alloc %zero : i32 -> !simulation.ref<i32>
      cf.br ^test
    ^dead(%i: i32):
      %again = arith.cmpi slt, %i, %x : i32
      cf.cond_br %again, ^body, ^start
    ^body:
      %next = arith.addi %i, %one : i32
      cf.br ^dead(%next : i32)
    ^test:
      cf.cond_br %never, ^dead(%x : i32), ^start
    ^start:
      cf.br ^live(%zero : i32)
    ^live(%j: i32):
      %more = arith.cmpi ult, %j, %two : i32
      cf.cond_br %more, ^step, ^exit(%j : i32)
    ^step:
      %inc = arith.addi %j, %one : i32
      cf.br ^live(%inc : i32)
    ^exit(%result: i32):
      simulation.return %result : i32
    }
  }
}
