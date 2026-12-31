// RUN: talos-opt %s --talos-sim-prepare-inventory | FileCheck %s

// Net propagation samples the delay expression at run time (28.16).
// CHECK: talos.sv.timing.delay3
// CHECK: callee_name = "ix"{{.*}}folded_constant = "1", observable_index_call

!i = !talos.integral<32, true, false, 31 : 0, int>
!a = !talos.unpacked_array<2 x !i>
module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.subroutine @ix <{hierarchical_name = "ix", name = "ix", node_id = 2 : i64, semantic_type = !talos.subroutine<() -> !i, false>, subroutine_kind = 0 : i32}> {
      talos.sv.statement.expression_statement <{node_id = 3 : i64}> {
        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 4 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32}> {}
      }
      talos.sv.statement.return <{node_id = 5 : i64}> {
        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 6 : i64, semantic_type = !i}> {}
      }
    }
    talos.sv.symbol.variable @t <{name = "t", hierarchical_name = "t", node_id = 7 : i64, semantic_type = !a}> {}
    talos.sv.symbol.net @w <{hierarchical_name = "w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {simulation.runtime_propagation_unit_delay = false} {
      talos.sv.timing.delay3 <{delay_count = 1 : i64, node_id = 9 : i64}> {
        talos.sv.expression.element_select <{node_id = 10 : i64, semantic_type = !i}> {
          talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t", referenced_symbol = @r::@t, semantic_type = !a}> {}
          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 12 : i64, referenced_path = "ix", referenced_symbol = @r::@ix, semantic_type = !i, subroutine_kind = 0 : i32}> attributes {folded_constant = "1"} {}
        }
      }
    }
  }
}
