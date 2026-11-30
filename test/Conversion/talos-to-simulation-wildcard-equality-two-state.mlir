// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 11.4.6: `==?` yields x when the left operand holds an x or z
// against a non-wildcard bit of the right operand. A two-state left operand
// never can, so `bit [2:0] ==? logic [2:0]` has type `bit` even though the
// operands meet on the four-state plane. The comparison still belongs on that
// plane -- simulation.logic.compare requires a four-state result for the
// wildcard kinds -- and is narrowed to the expression type afterwards.
module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @s2.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 2 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s3.m <{hierarchical_name = "m", name = "m", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s4.lhs <{hierarchical_name = "m.lhs", lifetime = 1 : i32, name = "lhs", node_id = 4 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.variable @s5.rhs <{hierarchical_name = "m.rhs", lifetime = 1 : i32, name = "rhs", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.result <{hierarchical_name = "m.result", lifetime = 1 : i32, name = "result", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "m", node_id = 7 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 9 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "m.result", referenced_symbol = @s1.$root::@s2.m::@s3.m::@s6.result, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
              }
              // operator_kind 17 is the wildcard equality operator.
              talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 17 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "m.lhs", referenced_symbol = @s1.$root::@s2.m::@s3.m::@s4.lhs, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                }
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "m.rhs", referenced_symbol = @s1.$root::@s2.m::@s3.m::@s5.rhs, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: %[[WILD:.*]] = simulation.logic.compare wild_eq %{{.*}}, %{{.*}} : (!simulation.logic<3>, !simulation.logic<3>) -> !simulation.logic<1>
// CHECK-NEXT: %[[BIT:.*]] = simulation.logic.to_bits %[[WILD]] : !simulation.logic<1> -> i1
// CHECK-NEXT: simulation.ref.store %[[BIT]]
