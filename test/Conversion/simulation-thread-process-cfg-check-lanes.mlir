// RUN: talos-opt %s -split-input-file -verify-diagnostics --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg{check-only=true single-valued-arguments=true})))'
//
// The pass makes the same check of its own result.
// RUN: talos-opt %s -split-input-file -verify-diagnostics --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg{single-valued-arguments=true})))'

// Every edge into a block argument that restores a value passes this value.
module {
  simulation.design @one_value {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @one_value(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      cf.cond_br %c, ^left, ^right
    ^left:
      simulation.suspend.delay %delay to ^resume(%square : i32)
    ^right:
      cf.br ^resume(%square : i32)
    ^resume(%restored: i32):
      %sum = arith.addi %restored, %a : i32
      simulation.return
    }
  }
}

// -----

// A pure expression computed again from the same values is equal.
module {
  simulation.design @recomputed {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @recomputed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %delay = simulation.time.constant 1
      cf.cond_br %c, ^left, ^right
    ^left:
      %square = arith.muli %a, %a : i32
      %first = arith.addi %square, %a : i32
      simulation.suspend.delay %delay to ^resume(%first : i32)
    ^right:
      %same = arith.muli %a, %a : i32
      %second = arith.addi %same, %a : i32
      simulation.suspend.delay %delay to ^resume(%second : i32)
    ^resume(%restored: i32):
      %sum = arith.addi %restored, %a : i32
      simulation.return
    }
  }
}

// -----

// The argument itself is the value that it restored in the iteration before.
module {
  simulation.design @loop {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @loop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^loop(%square : i32)
    ^loop(%restored: i32):
      %sum = arith.addi %restored, %a : i32
      %again = simulation.time.constant 1
      simulation.suspend.delay %again to ^loop(%restored : i32)
    }
  }
}

// -----

// One edge passes another value.
module {
  simulation.design @another {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @another(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %square = arith.muli %a, %a : i32
      // expected-note @+1 {{the value is}}
      %other = arith.addi %a, %a : i32
      %delay = simulation.time.constant 1
      cf.cond_br %c, ^left, ^right
    ^left:
      // expected-error @+1 {{internal error: a value is restored from another one after a suspension}}
      simulation.suspend.delay %delay to ^resume(%square : i32)
    ^right:
      simulation.suspend.delay %delay to ^resume(%other : i32)
    ^resume(%restored: i32):
      %sum = arith.addi %restored, %a : i32
      simulation.return
    }
  }
}

// -----

// Two arguments restore one value, and one edge passes another value to the
// second.
module {
  simulation.design @two_lanes_rev {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @two_lanes_rev(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      // expected-note @+1 {{the value is}}
      %square = arith.muli %a, %a : i32
      %other = arith.addi %a, %a : i32
      %delay = simulation.time.constant 1
      cf.cond_br %c, ^left, ^right
    ^left:
      // expected-error @+1 {{internal error: a value is restored from another one after a suspension}}
      simulation.suspend.delay %delay to ^resume(%square, %other : i32, i32)
    ^right:
      simulation.suspend.delay %delay to ^resume(%square, %square : i32, i32)
    ^resume(%one: i32, %two: i32):
      %sum = arith.addi %one, %two : i32
      simulation.return
    }
  }
}

// -----

// The same with the edges exchanged.
module {
  simulation.design @two_lanes {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @two_lanes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}, %c: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %square = arith.muli %a, %a : i32
      // expected-note @+1 {{the value is}}
      %other = arith.addi %a, %a : i32
      %delay = simulation.time.constant 1
      cf.cond_br %c, ^left, ^right
    ^left:
      // expected-error @+1 {{internal error: a value is restored from another one after a suspension}}
      simulation.suspend.delay %delay to ^resume(%square, %square : i32, i32)
    ^right:
      simulation.suspend.delay %delay to ^resume(%square, %other : i32, i32)
    ^resume(%one: i32, %two: i32):
      %sum = arith.addi %one, %two : i32
      simulation.return
    }
  }
}
