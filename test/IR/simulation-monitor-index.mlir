// RUN: talos-opt %s -talos-sim-private-argument-copies -verify-diagnostics -o /dev/null

// A monitor may keep a selector in its own cell in Postponed. It may
// not write a captured variable (IEEE 1800-2023 4.4.2.9, 21.2.3).
module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor"
    simulation.func private @monitor(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %external: !simulation.ref<i1> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32}>
        attributes {simulation.persistent_monitor} {
      %bit = arith.constant true
      %cell = simulation.ref.alloc %bit : i1 -> !simulation.ref<i1>
      cf.br ^next(%cell : !simulation.ref<i1>)
    ^next(%index: !simulation.ref<i1>):
      simulation.ref.store %bit to %index : i1, !simulation.ref<i1>
      // expected-error @below {{this changes a variable or net, which is not allowed in the Postponed region}}
      simulation.ref.store %bit to %external : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}
