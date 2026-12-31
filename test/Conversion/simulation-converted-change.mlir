// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A change after conversion watches the full range (7.3.1, 9.4.2).
// CHECK: effect = watch, resource = storage
// CHECK-SAME: width = 17
// CHECK-SAME: trigger = change_to_bits
module {
  simulation.design @change {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<17> design
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.wait"
    simulation.func @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %v = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<17>>
      simulation.suspend.any %v edges [4] to ^done : !simulation.ref<!simulation.logic<17>>
    ^done:
      simulation.return
    }
  }
}
