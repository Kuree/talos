// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-sampled-calls))' --verify-diagnostics

// A read with no sampling rule must not silently use current driver state.
!ctx = !simulation.context
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 always hierarchy "top"
    simulation.code_unit.decl 2 in 0 function hierarchy "test"
    simulation.func @top(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %f = simulation.call @test(%ctx) {simulation.reads_sampled_values} : (!ctx) -> i32
      simulation.return
    }
    simulation.func @test(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %n = simulation.net.null : !simulation.net<i1>
      // expected-error @+1 {{cannot sample 'simulation.net.count_drivers'}}
      %a:5 = simulation.net.count_drivers %n : !simulation.net<i1>
      simulation.return %a#1 : i32
    }
  }
}
