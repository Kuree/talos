// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// The count and the wait use the same bit of an ascending net (D.2).
// CHECK: effect = watch, resource = net, {{.*}}low = 1, width = 1
// CHECK: %[[BIT:.*]] = simulation.net.extract %{{.*}} from 1
// CHECK: simulation.suspend.change %[[BIT]]

!b = !talos.integral<1, false, false, 0 : 0, bit>
!l = !talos.integral<1, false, true, 0 : 0, logic>
!net = !talos.ranged_packed_array<0 : 129 x !l>
!i = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 4 : i64, semantic_type = !net}> {}
        talos.sv.symbol.variable @c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 5 : i64, semantic_type = !b}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.c", referenced_symbol = @r::@top::@body::@c, semantic_type = !b}> {}
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$countdrivers", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !b, subroutine_kind = 0 : i32}> {
                talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !l}> {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.a", referenced_symbol = @r::@top::@body::@a, semantic_type = !net}> {}
                  talos.sv.expression.integer_literal <{constant_value = "128", node_id = 13 : i64, semantic_type = !i}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
