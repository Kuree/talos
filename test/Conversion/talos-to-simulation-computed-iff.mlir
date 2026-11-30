// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.simulation_computed_iff <{definition_kind = 0 : i32, hierarchical_name = "simulation_computed_iff", name = "simulation_computed_iff", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_computed_iff <{hierarchical_name = "simulation_computed_iff", is_uninstantiated = false, name = "simulation_computed_iff", node_id = 3 : i64, referenced_path = "simulation_computed_iff", referenced_symbol = @s0.simulation_computed_iff}> {
      talos.sv.symbol.instance_body @s4.simulation_computed_iff <{hierarchical_name = "simulation_computed_iff", name = "simulation_computed_iff", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clock <{hierarchical_name = "simulation_computed_iff.clock", lifetime = 1 : i32, name = "clock", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.left <{hierarchical_name = "simulation_computed_iff.left", lifetime = 1 : i32, name = "left", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.right <{hierarchical_name = "simulation_computed_iff.right", lifetime = 1 : i32, name = "right", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "simulation_computed_iff", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 10 : i64}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "simulation_computed_iff.clock", referenced_symbol = @s1.$root::@s3.simulation_computed_iff::@s4.simulation_computed_iff::@s5.clock, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "simulation_computed_iff.left", referenced_symbol = @s1.$root::@s3.simulation_computed_iff::@s4.simulation_computed_iff::@s6.left, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "simulation_computed_iff.right", referenced_symbol = @s1.$root::@s3.simulation_computed_iff::@s4.simulation_computed_iff::@s7.right, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "simulation_computed_iff.left", referenced_symbol = @s1.$root::@s3.simulation_computed_iff::@s4.simulation_computed_iff::@s6.left, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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

// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 observer
// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 observer
// CHECK: %[[PRIMARY:.*]] = simulation.observer.bind
// CHECK-SAME: : !simulation.observer<!simulation.logic<1>>
// CHECK: %[[CONDITION:.*]] = simulation.observer.bind
// CHECK-SAME: : !simulation.observer<i1>
// CHECK: simulation.suspend.observe %[[PRIMARY]], {{%.*}}, %[[CONDITION]]
// CHECK-SAME: conditions 1 edges [1] indices [0]
// CHECK-NOT: talos.sv.
