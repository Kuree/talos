// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 10.9.1 and 10.9.2: a member or index key claims its own
// element and `default:` covers the rest. An index key is written in the
// array's declared range, so `[3:0]` puts index 2 at element ordinal 1.
// Constant-expression keys remain structural constants when --two-state
// retains their source value in elaborated_constant instead of folded_constant.

module {
  talos.sv.symbol.definition @s0.assignment_pattern_keys <{definition_kind = 0 : i32, hierarchical_name = "assignment_pattern_keys", name = "assignment_pattern_keys", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.assignment_pattern_keys <{hierarchical_name = "assignment_pattern_keys", is_uninstantiated = false, name = "assignment_pattern_keys", node_id = 3 : i64, referenced_path = "assignment_pattern_keys", referenced_symbol = @s0.assignment_pattern_keys}> {
      talos.sv.symbol.instance_body @s4.assignment_pattern_keys <{hierarchical_name = "assignment_pattern_keys", name = "assignment_pattern_keys", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.named <{hierarchical_name = "assignment_pattern_keys.named", lifetime = 1 : i32, name = "named", node_id = 5 : i64, semantic_type = !talos.source_aggregate<"assignment_pattern_keys", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> {
        }
        talos.sv.symbol.variable @s6.indexed <{hierarchical_name = "assignment_pattern_keys.indexed", lifetime = 1 : i32, name = "indexed", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "assignment_pattern_keys", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.source_aggregate<"assignment_pattern_keys", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "assignment_pattern_keys.named", referenced_symbol = @s1.$root::@s3.assignment_pattern_keys::@s4.assignment_pattern_keys::@s5.named, semantic_type = !talos.source_aggregate<"assignment_pattern_keys", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.structured_assignment_pattern <{has_default_setter = true, index_setter_count = 0 : i64, member_setter_count = 1 : i64, member_setter_ordinals = array<i64: 1>, node_id = 13 : i64, semantic_type = !talos.source_aggregate<"assignment_pattern_keys", false, false, false, false, false, false, 0, 96, 96, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "b", ordinal = 1 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}, {name = "c", ordinal = 2 : i32, packed_offset = 0 : i64, type = !talos.integral<32, true, false, 31 : 0, int>}]>, type_setter_count = 0 : i64}> attributes {is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "20", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "40", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "assignment_pattern_keys.indexed", referenced_symbol = @s1.$root::@s3.assignment_pattern_keys::@s4.assignment_pattern_keys::@s6.indexed, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.structured_assignment_pattern <{has_default_setter = true, index_setter_count = 2 : i64, member_setter_count = 0 : i64, member_setter_ordinals = array<i64>, node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>, type_setter_count = 0 : i64}> attributes {is_signed = false} {
                    talos.sv.expression.binary_op <{operator_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {elaborated_constant = "2", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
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
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-DAG: %[[FALSE:.*]] = simulation.logic.constant false, false
// CHECK-DAG: %[[TRUE:.*]] = simulation.logic.constant true, false
// CHECK-DAG: %[[TWENTY:.*]] = arith.constant 20 : i32
// CHECK-DAG: %[[FORTY:.*]] = arith.constant 40 : i32
// CHECK: simulation.aggregate.construct %[[FORTY]], %[[TWENTY]], %[[FORTY]] :
// CHECK: simulation.aggregate.construct %[[FALSE]], %[[TRUE]], %[[FALSE]], %[[TRUE]] :
// CHECK-SAME: -> !simulation.packed_array<3 : 0 x !simulation.logic<1>>
