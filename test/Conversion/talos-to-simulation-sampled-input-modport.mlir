// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Sampling an array element or struct field takes its address through the input
// modport and reads that location (16.5.1, 25.5).
// CHECK-NOT: sampled_dynamic
// CHECK: simulation.assert.sampled_read {{.*}} -> !simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.assert.sampled_read {{.*}} -> i32
// CHECK: simulation.assert.sampled_read {{.*}} -> !simulation.packed_array<143 : 0 x !simulation.logic<1>>
// CHECK: simulation.display
// CHECK-NOT: sampled_dynamic

!i = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.ranged_unpacked_array<0 : 1 x !i>
!wide = !talos.ranged_packed_array<143 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!record = !talos.source_aggregate<"Bus", false, false, false, false, false, false, 0, 144, 144, 0, [
  {name = "n", ordinal = 0 : i32, packed_offset = 0 : i64, type = !wide}]>
!v = !talos.virtual_interface<@root::@body::@a, "rd">
module {
  talos.sv.symbol.definition @bus <{definition_kind = 1 : i32, hierarchical_name = "Bus", name = "Bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.instance @a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 5 : i64, referenced_path = "Bus", referenced_symbol = @bus}> {
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.a", name = "Bus", node_id = 6 : i64}> attributes {virtual_interface_identity = @root::@body::@a, vpi_scope_kind = 601 : i32} {
            talos.sv.type.unpacked_struct_type @t <{hierarchical_name = "top.a", node_id = 22 : i64, semantic_type = !record}> {
              talos.sv.symbol.field @n <{bit_offset = 0 : i64, field_index = 0 : i64, hierarchical_name = "top.a.n", name = "n", node_id = 23 : i64, semantic_type = !wide}> {}
            }
            talos.sv.symbol.variable @r <{hierarchical_name = "top.a.r", lifetime = 1 : i32, name = "r", node_id = 17 : i64, semantic_type = !record}> {}
            talos.sv.symbol.variable @q <{hierarchical_name = "top.a.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !q}> {}
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !v}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !i}> {
                  talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = "top.a.q", referenced_symbol = @root::@top::@body::@a::@b::@q, semantic_type = !q}> attributes {member_name = "q", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "rd"} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !v}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 15 : i64, semantic_type = !i}> {}
                }
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 18 : i64, semantic_type = !wide, subroutine_kind = 0 : i32}> {
                talos.sv.expression.member_access <{node_id = 19 : i64, referenced_path = "top.a.n", referenced_symbol = @root::@top::@body::@a::@b::@t::@n, semantic_type = !wide}> attributes {field_ordinal = 0 : i64, member_name = "n"} {
                  talos.sv.expression.member_access <{node_id = 20 : i64, referenced_path = "top.a.r", referenced_symbol = @root::@top::@body::@a::@b::@r, semantic_type = !record}> attributes {member_name = "r", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "rd"} {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !v}> {}
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}
