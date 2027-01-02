// RUN: talos-opt %s --test-talos-bounded-loops -o /dev/null 2>&1 | FileCheck %s

// CHECK: @counted_loop finite=true loops=1 activation_loops=1
// CHECK-NEXT: loop 0 init=0 limit=16 stride=2 add=true signed=true body=[0,14] exit=[0,16]
// CHECK: @unbounded_loop finite=false loops=0 activation_loops=0
// CHECK: @post_suspend_loop finite=false loops=1 activation_loops=0

!c = !simulation.context
module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "counted_loop"
    simulation.code_unit.decl 2 in 0 function hierarchy "unbounded_loop"
    simulation.code_unit.decl 3 in 0 initial hierarchy "post_suspend_loop"

    simulation.func @counted_loop(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %c0 = arith.constant 0 : i32
      %c2 = arith.constant 2 : i32
      %c16 = arith.constant 16 : i32
      cf.br ^header(%c0 : i32)
    ^header(%i: i32):
      %cond = arith.cmpi slt, %i, %c16 : i32
      cf.cond_br %cond, ^body, ^exit
    ^body:
      %next = arith.addi %i, %c2 : i32
      cf.br ^header(%next : i32)
    ^exit:
      simulation.return %i : i32
    }

    simulation.func @unbounded_loop(%ctx: !c {simulation.capture_kind = 0 : i32}, %flag: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      cf.br ^header
    ^header:
      cf.cond_br %flag, ^header, ^exit
    ^exit:
      simulation.return
    }

    simulation.func @post_suspend_loop(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %d = simulation.time.constant 1
      simulation.suspend.delay %d to ^after
    ^after:
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c4 = arith.constant 4 : i32
      cf.br ^header(%c0 : i32)
    ^header(%i: i32):
      %cond = arith.cmpi slt, %i, %c4 : i32
      cf.cond_br %cond, ^body, ^exit
    ^body:
      %next = arith.addi %i, %c1 : i32
      cf.br ^header(%next : i32)
    ^exit:
      simulation.return
    }
  }
}
