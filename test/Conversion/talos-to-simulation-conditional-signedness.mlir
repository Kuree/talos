// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.8.2: a context-determined operand is first coerced to the
// type of the expression and only then extended, so the signed arm of a
// conditional whose result is unsigned must be zero-extended.

module {
  talos.sv.symbol.definition @s0.conditional_signedness <{definition_kind = 0 : i32, hierarchical_name = "conditional_signedness", name = "conditional_signedness", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.conditional_signedness <{hierarchical_name = "conditional_signedness", is_uninstantiated = false, name = "conditional_signedness", node_id = 3 : i64, referenced_path = "conditional_signedness", referenced_symbol = @s0.conditional_signedness}> {
      talos.sv.symbol.instance_body @s4.conditional_signedness <{hierarchical_name = "conditional_signedness", name = "conditional_signedness", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.arm <{hierarchical_name = "conditional_signedness.arm", lifetime = 1 : i32, name = "arm", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.other <{hierarchical_name = "conditional_signedness.other", lifetime = 1 : i32, name = "other", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.result <{hierarchical_name = "conditional_signedness.result", lifetime = 1 : i32, name = "result", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "conditional_signedness", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "conditional_signedness.result", referenced_symbol = @s1.$root::@s3.conditional_signedness::@s4.conditional_signedness::@s7.result, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "conditional_signedness.other", referenced_symbol = @s1.$root::@s3.conditional_signedness::@s4.conditional_signedness::@s6.other, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
                talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "conditional_signedness.arm", referenced_symbol = @s1.$root::@s3.conditional_signedness::@s4.conditional_signedness::@s5.arm, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "conditional_signedness.other", referenced_symbol = @s1.$root::@s3.conditional_signedness::@s4.conditional_signedness::@s6.other, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-NOT: simulation.logic.resize {{.*}} signed = true : !simulation.logic<2> -> !simulation.logic<3>
// CHECK: simulation.logic.resize {{.*}} signed = false : !simulation.logic<2> -> !simulation.logic<3>
// CHECK-NOT: talos.sv.
