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

// CHECK: simulation.code_unit.decl {{[0-9]+}} in 1 observer
// CHECK: simulation.observer.bind @observer_{{[0-9]+}}_{{[0-9]+}}
// CHECK-SAME: captures 2 : !simulation.observer<i1>
// CHECK: simulation.suspend.observe
// CHECK-SAME: conditions 0 edges [0] indices [-1]
// CHECK: simulation.func private @observer_
// CHECK-SAME: -> i1
// CHECK-SAME: entry_kind = 14
// CHECK-NOT: talos.sv.
