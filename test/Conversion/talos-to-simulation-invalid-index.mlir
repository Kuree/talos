// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// 7.8.4. The conversion to a two-state key and the truncation to a
// four-state key both have a known fold. Neither names a valid key.
// CHECK: simulation.assoc.read {{.*}}!simulation.assoc_array<i32, i32, true, false>, !simulation.logic<32>
// CHECK: simulation.logic.constant 0 : i65, -1 : i65
// CHECK: simulation.assoc.write {{.*}}!simulation.assoc_array<!simulation.logic<65>, i32, false, false>, !simulation.logic<65>

!int = !talos.integral<32, true, false, 31 : 0, int>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!wide = !talos.ranged_packed_array<64 : 0 x !logic>
!key = !talos.ranged_packed_array<128 : 0 x !logic>
!a = !talos.assoc<!int, !int, false>
!b = !talos.assoc<!wide, !int, false>
module {
  talos.sv.symbol.root @r <{hierarchical_name = "root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1 : i64, time_unit_fs = 1 : i64} {
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 4 : i64, semantic_type = !a}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 5 : i64, semantic_type = !b}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !int}> {
              talos.sv.expression.element_select <{node_id = 9 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.b", referenced_symbol = @r::@top::@body::@b, semantic_type = !b}> {}
                talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !wide}> attributes {folded_constant = "65'b1", is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "129'hz000000000000000001", node_id = 12 : i64, semantic_type = !key}> {}
                }
              }
              talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @r::@top::@body::@a, semantic_type = !a}> {}
                talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !int}> attributes {folded_constant = "0", is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 16 : i64, semantic_type = !logic}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
