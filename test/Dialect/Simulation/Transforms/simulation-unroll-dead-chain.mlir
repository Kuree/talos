// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-unroll-bounded-loops)))' | FileCheck %s

// The value that the loop computes is not used, and each step of it chooses the
// next one with a branch. The copies of the loop body go away one by one from
// the last, which takes more rounds of simplification than the driver allows.
// That is no error: the loop is replicated or stays, and the pass succeeds.
simulation.design @dead_chain {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
  simulation.func private @f(
      %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
      %a: i32 {simulation.capture_kind = 2 : i32}) -> i32
      <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %zero = arith.constant 0 : i32
    %one = arith.constant 1 : i32
    %limit = arith.constant 24 : i32
    cf.br ^header(%a, %zero : i32, i32)
  ^header(%k: i32, %i: i32):
    %more = arith.cmpi slt, %i, %limit : i32
    cf.cond_br %more, ^body, ^exit
  ^body:
    %bits = arith.addi %k, %i : i32
    %odd = arith.trunci %bits : i32 to i1
    cf.cond_br %odd, ^then, ^else
  ^then:
    %product = arith.muli %k, %a : i32
    cf.br ^latch(%product : i32)
  ^else:
    %sum = arith.xori %k, %a : i32
    cf.br ^latch(%sum : i32)
  ^latch(%next: i32):
    %step = arith.addi %i, %one : i32
    cf.br ^header(%next, %step : i32, i32)
  ^exit:
    simulation.return %one : i32
  }
}

// CHECK-LABEL: simulation.func private @f(
// CHECK: simulation.return %{{.*}} : i32
