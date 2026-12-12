// RUN: talos-opt %s --talos-sim-simplify-bodies | FileCheck %s

// Clearing the entry poll leaves two backedges with the same operand.
// CF's uniform argument pattern can then turn the identity into a self-use
// even in the small rewrite seeded only with branches on cleared polls.
// CHECK-LABEL: simulation.func @poll(
// CHECK-NOT: simulation.termination.requested
// CHECK-NOT: arith.addi
// CHECK-NOT: cf.cond_br
// CHECK: simulation.return
module {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "poll"
    simulation.func @poll(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %x: i32 {simulation.capture_kind = 1 : i32}, %flag: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %zero = arith.constant 0 : i32
      cf.br ^test
    ^loop(%i: i32):
      %next = arith.addi %i, %zero : i32
      cf.cond_br %flag, ^left, ^right
    ^left:
      %a = simulation.termination.requested %ctx
      cf.cond_br %a, ^exit, ^loop(%next : i32)
    ^right:
      %b = simulation.termination.requested %ctx
      cf.cond_br %b, ^exit, ^loop(%next : i32)
    ^test:
      %poll = simulation.termination.requested %ctx
      cf.cond_br %poll, ^loop(%x : i32), ^exit
    ^exit:
      simulation.return
    }
  }
}
