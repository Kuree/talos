// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.unbased_parameter <{definition_kind = 0 : i32, hierarchical_name = "unbased_parameter", name = "unbased_parameter", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unbased_parameter <{hierarchical_name = "unbased_parameter", is_uninstantiated = false, name = "unbased_parameter", node_id = 3 : i64, referenced_path = "unbased_parameter", referenced_symbol = @s0.unbased_parameter}> {
      talos.sv.symbol.instance_body @s4.unbased_parameter <{hierarchical_name = "unbased_parameter", name = "unbased_parameter", node_id = 4 : i64}> {
        talos.sv.symbol.parameter @s5.fill <{constant_value = "1'b1", hierarchical_name = "unbased_parameter.fill", name = "fill", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "1'b1", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
          }
        }
        talos.sv.symbol.variable @s7.result <{hierarchical_name = "unbased_parameter.result", lifetime = 1 : i32, name = "result", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "unbased_parameter", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "unbased_parameter.result", referenced_symbol = @s1.$root::@s3.unbased_parameter::@s4.unbased_parameter::@s7.result, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
              }
              talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "unbased_parameter.fill", referenced_symbol = @s1.$root::@s3.unbased_parameter::@s4.unbased_parameter::@s5.fill, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[WIDE:.*]] = simulation.logic.constant 1 : i4, 0 : i4 : !simulation.logic<4>
// CHECK: %[[ARRAY:.*]] = simulation.packed.unflatten %[[WIDE]]
// CHECK: simulation.ref.store %[[ARRAY]]
// CHECK-NOT: talos.sv.
