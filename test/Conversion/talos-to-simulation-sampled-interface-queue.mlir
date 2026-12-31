// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// The receiver and member are sampled where the expression runs. A sampler
// that starts at time zero would dereference v before then (16.5.1, 25.9).
// CHECK-NOT: sampled_dynamic
// CHECK: simulation.assert.sampled_read {{.*}} -> !simulation.virtual_interface
// CHECK: simulation.virtual_interface.scope
// CHECK: simulation.assert.sampled_read {{.*}} -> !simulation.queue
// CHECK: simulation.container.read
// CHECK-NOT: sampled_dynamic

!i = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!i, 0>
!v = !talos.virtual_interface<@root::@body::@a, "">
module {
  talos.sv.symbol.definition @bus <{definition_kind = 1 : i32, hierarchical_name = "Bus", name = "Bus", node_id = 0 : i64}> {}
  talos.sv.symbol.definition @def <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @def}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.instance @a <{hierarchical_name = "top.a", is_uninstantiated = false, name = "a", node_id = 5 : i64, referenced_path = "Bus", referenced_symbol = @bus}> {
          talos.sv.symbol.instance_body @b <{hierarchical_name = "top.a", name = "Bus", node_id = 6 : i64}> attributes {virtual_interface_identity = @root::@body::@a, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @q <{hierarchical_name = "top.a.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !q}> {}
          }
        }
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !v}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @root::@top::@body}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !i, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 12 : i64, semantic_type = !i}> {
                  talos.sv.expression.member_access <{node_id = 13 : i64, referenced_path = "top.a.q", referenced_symbol = @root::@top::@body::@a::@b::@q, semantic_type = !q}> attributes {member_name = "q"} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !v}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 15 : i64, semantic_type = !i}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
