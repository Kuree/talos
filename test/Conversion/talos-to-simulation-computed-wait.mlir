// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.simulation_computed_wait <{definition_kind = 0 : i32, hierarchical_name = "simulation_computed_wait", name = "simulation_computed_wait", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_computed_wait <{hierarchical_name = "simulation_computed_wait", is_uninstantiated = false, name = "simulation_computed_wait", node_id = 3 : i64, referenced_path = "simulation_computed_wait", referenced_symbol = @s0.simulation_computed_wait}> {
      talos.sv.symbol.instance_body @s4.simulation_computed_wait <{hierarchical_name = "simulation_computed_wait", name = "simulation_computed_wait", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.left <{hierarchical_name = "simulation_computed_wait.left", lifetime = 1 : i32, name = "left", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.right <{hierarchical_name = "simulation_computed_wait.right", lifetime = 1 : i32, name = "right", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "simulation_computed_wait", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 19 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "simulation_computed_wait.left", referenced_symbol = @s1.$root::@s3.simulation_computed_wait::@s4.simulation_computed_wait::@s5.left, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "simulation_computed_wait.right", referenced_symbol = @s1.$root::@s3.simulation_computed_wait::@s4.simulation_computed_wait::@s6.right, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "simulation_computed_wait.left", referenced_symbol = @s1.$root::@s3.simulation_computed_wait::@s4.simulation_computed_wait::@s5.left, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
                talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>}> {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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

// IEEE 1800-2023 9.4, 9.4.3: the process tests `left && right` itself, waits
// for a change of either signal and tests the condition again when it runs.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[LEFT:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: %[[RIGHT:arg[0-9]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK: cf.br ^[[TEST:bb[0-9]+]]
// CHECK: ^[[TEST]]:
// CHECK-NEXT: simulation.ref.load %[[LEFT]]
// CHECK: simulation.suspend.any %[[LEFT]], %[[RIGHT]] edges [0, 0] to ^[[TEST]]
// CHECK-SAME: schedule.condition_wait, schedule.procedural_event_wait
// CHECK: simulation.ref.load %[[RIGHT]]
// CHECK: %[[TRUE:.*]] = simulation.logic.is_true
// CHECK-NEXT: cf.cond_br %[[TRUE]], ^bb{{[0-9]+}}, ^bb{{[0-9]+}}
// CHECK-NOT: simulation.suspend.observe
// CHECK-NOT: talos.sv.
