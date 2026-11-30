// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.unsupported_computed_event <{definition_kind = 0 : i32, hierarchical_name = "unsupported_computed_event", name = "unsupported_computed_event", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.unsupported_computed_event <{hierarchical_name = "unsupported_computed_event", is_uninstantiated = false, name = "unsupported_computed_event", node_id = 3 : i64, referenced_path = "unsupported_computed_event", referenced_symbol = @s0.unsupported_computed_event}> {
      talos.sv.symbol.instance_body @s4.unsupported_computed_event <{hierarchical_name = "unsupported_computed_event", name = "unsupported_computed_event", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.lhs <{hierarchical_name = "unsupported_computed_event.lhs", lifetime = 1 : i32, name = "lhs", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.rhs <{hierarchical_name = "unsupported_computed_event.rhs", lifetime = 1 : i32, name = "rhs", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.result <{hierarchical_name = "unsupported_computed_event.result", lifetime = 1 : i32, name = "result", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "unsupported_computed_event", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
              talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 5 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "unsupported_computed_event.lhs", referenced_symbol = @s1.$root::@s3.unsupported_computed_event::@s4.unsupported_computed_event::@s5.lhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "unsupported_computed_event.rhs", referenced_symbol = @s1.$root::@s3.unsupported_computed_event::@s4.unsupported_computed_event::@s6.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "unsupported_computed_event.result", referenced_symbol = @s1.$root::@s3.unsupported_computed_event::@s4.unsupported_computed_event::@s7.result, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.conversion <{node_id = 17 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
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

// CHECK: simulation.observer.bind
// CHECK: simulation.suspend.observe
// CHECK-SAME: conditions 0 edges [1] indices [-1]
// CHECK: simulation.func private @observer_
// CHECK: simulation.logic.binary and
// CHECK-NOT: talos.sv.
