// RUN: talos-opt %s -talos-sim-private-argument-copies --split-input-file -verify-diagnostics -o /dev/null

// IEEE 1800-2023 16.4 and 4.4.2.9. Follow calls from the Postponed
// region to check the task, including calls to other tasks.
module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "report"
    simulation.code_unit.decl 2 in 0 task hierarchy "show"
    simulation.func @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}> {
      simulation.task.call @show(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    simulation.func private @show(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "report"
    simulation.code_unit.decl 2 in 0 task hierarchy "show"
    simulation.func @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}> {
      // expected-error @below {{this waits, which is not allowed in the Postponed region}}
      simulation.task.call @show(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    simulation.func private @show(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 2 : i64}> {
      // expected-note @below {{it happens here}}
      simulation.suspend.forever to ^done
    ^done:
      simulation.return
    }
  }
}
