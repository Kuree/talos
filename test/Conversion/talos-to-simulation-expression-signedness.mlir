// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.expression_signedness <{definition_kind = 0 : i32, hierarchical_name = "expression_signedness", name = "expression_signedness", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.expression_signedness <{hierarchical_name = "expression_signedness", is_uninstantiated = false, name = "expression_signedness", node_id = 3 : i64, referenced_path = "expression_signedness", referenced_symbol = @s0.expression_signedness}> {
      talos.sv.symbol.instance_body @s4.expression_signedness <{hierarchical_name = "expression_signedness", name = "expression_signedness", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "expression_signedness.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s15.result <{hierarchical_name = "expression_signedness.result", lifetime = 1 : i32, name = "result", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "expression_signedness", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "expression_signedness.result", referenced_symbol = @s1.$root::@s3.expression_signedness::@s4.expression_signedness::@s15.result, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 26 : i32, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "expression_signedness.value", referenced_symbol = @s1.$root::@s3.expression_signedness::@s4.expression_signedness::@s5.value, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "expression_signedness.result", referenced_symbol = @s1.$root::@s3.expression_signedness::@s4.expression_signedness::@s15.result, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = true} {
              }
              talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 26 : i32, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "expression_signedness.value", referenced_symbol = @s1.$root::@s3.expression_signedness::@s4.expression_signedness::@s5.value, semantic_type = !talos.ranged_packed_array<11 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.logic.shift right %
// CHECK: simulation.logic.shift right_arith
// CHECK-NOT: talos.sv.
