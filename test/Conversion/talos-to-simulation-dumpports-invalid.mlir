// RUN: talos-opt %s \
// RUN:   '--pass-pipeline=builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' \
// RUN:   --verify-diagnostics

module {
  simulation.design @bad_dumpports_scope {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.bad"
    simulation.func @bad(%ctx: !simulation.context
        {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.call <{
          argument_count = 1 : i64, callee_name = "$dumpports",
          constraint_restrictions = [], has_inline_constraints = false,
          has_iterator_expression = false, has_output_arguments = false,
          has_this_class = false, is_super_class = false,
          is_system_call = true, node_id = 2 : i64,
          semantic_type = !talos.void, subroutine_kind = 1 : i32,
          system_scope_path = "top"
        }> {
          // expected-error @+1 {{$dumpports selection must name a module instance}}
          talos.sv.expression.arbitrary_symbol <{
            node_id = 3 : i64, referenced_path = "top.value",
            referenced_symbol = @missing, semantic_type = !talos.void
          }> {
          }
        }
      }
      simulation.return
    }
  }
}
