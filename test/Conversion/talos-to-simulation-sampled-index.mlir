// RUN: talos-opt %s --talos-sim-prepare | FileCheck %s

// Calls and current time indices run in the caller. Only the container
// and the static operands of the index are sampled (16.5.1).
!i = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!i, 0>
!wide = !talos.ranged_packed_array<159 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!a = !talos.dynarray<!wide>
!byte = !talos.integral<8, true, false, 7 : 0, byte>
module {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @u <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {simulation.vpi_top = true, time_precision_fs = 1 : i64, time_unit_fs = 1 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 4 : i64, semantic_type = !q}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 14 : i64, semantic_type = !a}> {}
        talos.sv.symbol.variable @s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 15 : i64, semantic_type = !talos.string}> {}
        talos.sv.symbol.subroutine @f <{hierarchical_name = "top.f", name = "f", node_id = 5 : i64, semantic_type = !talos.subroutine<() -> !i, false>, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 6 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 7 : i64, semantic_type = !i}> {}
          }
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.q", referenced_symbol = @root::@u::@b::@q, semantic_type = !q}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 13 : i64, referenced_path = "top.f", referenced_symbol = @root::@u::@b::@f, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !wide, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 18 : i64, semantic_type = !wide}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.a", referenced_symbol = @root::@u::@b::@a, semantic_type = !a}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 20 : i64, referenced_path = "top.f", referenced_symbol = @root::@u::@b::@f, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 22 : i64, semantic_type = !byte, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.s", referenced_symbol = @root::@u::@b::@s, semantic_type = !talos.string}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.f", referenced_symbol = @root::@u::@b::@f, semantic_type = !i, subroutine_kind = 0 : i32}> {}
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 27 : i64, semantic_type = !byte, subroutine_kind = 0 : i32}> {
              talos.sv.expression.element_select <{node_id = 28 : i64, semantic_type = !byte}> {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.s", referenced_symbol = @root::@u::@b::@s, semantic_type = !talos.string}> {}
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, semantic_type = !talos.time, subroutine_kind = 0 : i32}> {}
              }
            }
          }
        }
      }
    }
  }
}
// CHECK: simulation.design
// CHECK-NOT: sampled_dynamic
// CHECK-COUNT-4: talos.sv.expression.element_select
// CHECK-NOT: sampled_dynamic
