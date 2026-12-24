// RUN: talos-opt %s -split-input-file -verify-diagnostics --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg{check-only=true})))'

// A resumed activation has the captures, what it restores from the frame, and
// what it defines itself.
module {
  simulation.design @restored {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @restored(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume(%square : i32)
    ^resume(%restored: i32):
      %sum = arith.addi %restored, %a : i32
      cf.br ^next
    ^next:
      %again = arith.addi %sum, %restored : i32
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @missing {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @missing(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      // expected-note @+1 {{the value is}}
      %square = arith.muli %a, %a : i32
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
    ^resume:
      // expected-error @+1 {{internal error: a value is used after a suspension that does not restore it}}
      %sum = arith.addi %square, %a : i32
      simulation.return
    }
  }
}

// -----

// The body of a control boundary runs in the same activation. A disable
// resumes the process after it, in another one.
module {
  simulation.design @boundary {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "top.t"
    simulation.func private @boundary(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      // expected-note @+1 {{the value is}}
      %square = arith.muli %a, %a : i32
      %activation = simulation.control.enter 1
      simulation.control.boundary %activation resume ^resume body ^body
    ^body:
      %inside = arith.addi %square, %a : i32
      simulation.return
    ^resume:
      // expected-error @+1 {{internal error: a value is used after a suspension that does not restore it}}
      %after = arith.addi %square, %a : i32
      simulation.return
    }
  }
}
