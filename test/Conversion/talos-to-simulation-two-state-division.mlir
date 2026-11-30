// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Two-state division has no unknown result to fall back on, so the host
// instruction must never be handed a divisor that traps on it: dividing by
// zero yields zero (IEEE 1800-2017 11.4.4) rather than raising SIGFPE.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[ONE:.*]] = arith.constant 1 : i32
// CHECK-DAG: %[[ZERO:.*]] = arith.constant 0 : i32
// CHECK: %[[LHS:.*]] = simulation.ref.load
// CHECK: %[[BAD:.*]] = arith.cmpi eq, %[[LHS]], %[[ZERO]]
// CHECK: %[[SAFE:.*]] = arith.select %[[BAD]], %[[ONE]], %[[LHS]]
// CHECK: %[[QUOTIENT:.*]] = arith.divui %[[LHS]], %[[SAFE]]
// CHECK: arith.select %[[BAD]], %[[ZERO]], %[[QUOTIENT]]
// CHECK: %[[LHS2:.*]] = simulation.ref.load
// CHECK: %[[BAD2:.*]] = arith.cmpi eq, %[[LHS2]], %[[ZERO]]
// CHECK: %[[SAFE2:.*]] = arith.select %[[BAD2]], %[[ONE]], %[[LHS2]]
// CHECK: %[[REMAINDER:.*]] = arith.remui %[[LHS2]], %[[SAFE2]]
// CHECK: arith.select %[[BAD2]], %[[ZERO]], %[[REMAINDER]]

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.d <{hierarchical_name = "t.d", lifetime = 1 : i32, name = "d", node_id = 5 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "t.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "t", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.d", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.d, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                    talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 3 : i32, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "t.d", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.d, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.d", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.d, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "t.q", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.q, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                    talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 4 : i32, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.q", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.q, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "t.q", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.q, semantic_type = !talos.integral<32, false, false, 31 : 0, int>}> attributes {is_signed = false} {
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

