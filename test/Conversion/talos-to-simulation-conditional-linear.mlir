// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Each conditional arm must be lowered once. In particular, the nested false
// arm must not be cloned again for the ambiguous-condition path.
module {
  talos.sv.symbol.definition @s0.conditional_linear <{definition_kind = 0 : i32, hierarchical_name = "conditional_linear", name = "conditional_linear", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.conditional_linear <{hierarchical_name = "conditional_linear", is_uninstantiated = false, name = "conditional_linear", node_id = 3 : i64, referenced_path = "conditional_linear", referenced_symbol = @s0.conditional_linear}> {
      talos.sv.symbol.instance_body @s4.conditional_linear <{hierarchical_name = "conditional_linear", name = "conditional_linear", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.condition <{hierarchical_name = "conditional_linear.condition", lifetime = 1 : i32, name = "condition", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.result <{hierarchical_name = "conditional_linear.result", lifetime = 1 : i32, name = "result", node_id = 6 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "conditional_linear", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.real}> {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "conditional_linear.result", referenced_symbol = @s1.$root::@s3.conditional_linear::@s4.conditional_linear::@s6.result, semantic_type = !talos.real}> {
                  }
                  talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 13 : i64, semantic_type = !talos.real}> {
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "conditional_linear.condition", referenced_symbol = @s1.$root::@s3.conditional_linear::@s4.conditional_linear::@s5.condition, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.real_literal <{constant_value = "1.0", node_id = 15 : i64, semantic_type = !talos.real}> {
                    }
                    talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 16 : i64, semantic_type = !talos.real}> {
                      talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "conditional_linear.condition", referenced_symbol = @s1.$root::@s3.conditional_linear::@s4.conditional_linear::@s5.condition, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                      talos.sv.expression.real_literal <{constant_value = "2.0", node_id = 18 : i64, semantic_type = !talos.real}> {
                      }
                      talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 19 : i64, semantic_type = !talos.real}> {
                        talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "conditional_linear.condition", referenced_symbol = @s1.$root::@s3.conditional_linear::@s4.conditional_linear::@s5.condition, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                        }
                        talos.sv.expression.real_literal <{constant_value = "3.0", node_id = 21 : i64, semantic_type = !talos.real}> {
                        }
                        talos.sv.expression.real_literal <{constant_value = "4.0", node_id = 22 : i64, semantic_type = !talos.real}> {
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
  }
}

// CHECK-LABEL: simulation.func private @unit_0
// CHECK-COUNT-1: arith.constant 4.000000e+00 : f64
// CHECK-NOT: talos.sv.
