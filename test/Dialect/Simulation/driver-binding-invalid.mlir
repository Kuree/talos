// RUN: talos-opt %s --split-input-file --verify-diagnostics -o /dev/null

module {
  simulation.design @type {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "f"
    // expected-error @+1 {{driver binding requires a net driver type}}
    simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.driver_binding<descriptor = 0, type = i1, lvalueNode = 7>]} {
      simulation.return
    }
  }
}

// -----

module {
  simulation.design @node {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 task hierarchy "f"
    // expected-error @+1 {{lvalue node 7 has two driver bindings}}
    simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> attributes {simulation.bindings = [#simulation.driver_binding<descriptor = 0, type = !simulation.driver<i1>, lvalueNode = 7>, #simulation.driver_binding<descriptor = 1, type = !simulation.driver<i1>, lvalueNode = 7>]} {
      simulation.return
    }
  }
}
