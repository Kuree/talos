// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.binary_signedness <{definition_kind = 0 : i32, hierarchical_name = "binary_signedness", name = "binary_signedness", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.binary_signedness <{hierarchical_name = "binary_signedness", is_uninstantiated = false, name = "binary_signedness", node_id = 3 : i64, referenced_path = "binary_signedness", referenced_symbol = @s0.binary_signedness}> {
      talos.sv.symbol.instance_body @s4.binary_signedness <{hierarchical_name = "binary_signedness", name = "binary_signedness", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.lhs <{hierarchical_name = "binary_signedness.lhs", lifetime = 1 : i32, name = "lhs", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.rhs <{hierarchical_name = "binary_signedness.rhs", lifetime = 1 : i32, name = "rhs", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s7.equal <{hierarchical_name = "binary_signedness.equal", lifetime = 1 : i32, name = "equal", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "binary_signedness", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "binary_signedness.equal", referenced_symbol = @s1.$root::@s3.binary_signedness::@s4.binary_signedness::@s7.equal, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "binary_signedness.lhs", referenced_symbol = @s1.$root::@s3.binary_signedness::@s4.binary_signedness::@s5.lhs, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                  }
                }
                talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "binary_signedness.rhs", referenced_symbol = @s1.$root::@s3.binary_signedness::@s4.binary_signedness::@s6.rhs, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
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

// CHECK: %[[LHS:.*]] = simulation.ref.load
// CHECK: %[[FLAT:.*]] = simulation.packed.flatten %[[LHS]]
// CHECK: %[[EXTENDED:.*]] = simulation.logic.resize %[[FLAT]] signed = false : !simulation.logic<2> -> !simulation.logic<3>
// CHECK: simulation.logic.compare eq %[[EXTENDED]],
// CHECK-NOT: talos.sv.
