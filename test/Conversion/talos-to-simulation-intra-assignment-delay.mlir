// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.simulation_intra_assignment_delay <{definition_kind = 0 : i32, hierarchical_name = "simulation_intra_assignment_delay", name = "simulation_intra_assignment_delay", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_intra_assignment_delay <{hierarchical_name = "simulation_intra_assignment_delay", is_uninstantiated = false, name = "simulation_intra_assignment_delay", node_id = 3 : i64, referenced_path = "simulation_intra_assignment_delay", referenced_symbol = @s0.simulation_intra_assignment_delay}> {
      talos.sv.symbol.instance_body @s4.simulation_intra_assignment_delay <{hierarchical_name = "simulation_intra_assignment_delay", name = "simulation_intra_assignment_delay", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.values <{hierarchical_name = "simulation_intra_assignment_delay.values", lifetime = 1 : i32, name = "values", node_id = 5 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
        }
        talos.sv.symbol.variable @s6.rhs <{hierarchical_name = "simulation_intra_assignment_delay.rhs", lifetime = 1 : i32, name = "rhs", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.index <{hierarchical_name = "simulation_intra_assignment_delay.index", lifetime = 1 : i32, name = "index", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.variable @s8.amount <{hierarchical_name = "simulation_intra_assignment_delay.amount", lifetime = 1 : i32, name = "amount", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "simulation_intra_assignment_delay", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, has_timing_control = true, node_id = 13 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.timing.delay <{node_id = 14 : i64}> {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "simulation_intra_assignment_delay.amount", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s8.amount, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "simulation_intra_assignment_delay.values", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s5.values, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                    }
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "simulation_intra_assignment_delay.index", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s7.index, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "simulation_intra_assignment_delay.rhs", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s6.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 21 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.timing.delay <{node_id = 22 : i64}> {
                    talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "simulation_intra_assignment_delay.amount", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s8.amount, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "simulation_intra_assignment_delay.values", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s5.values, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>}> {
                    }
                    talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "simulation_intra_assignment_delay.index", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s7.index, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "simulation_intra_assignment_delay.rhs", referenced_symbol = @s1.$root::@s3.simulation_intra_assignment_delay::@s4.simulation_intra_assignment_delay::@s6.rhs, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

// Blocking intra-assignment timing evaluates the RHS before suspension and
// resolves the dynamic destination in the continuation.
// CHECK: %[[BLOCKING_RHS:.*]] = simulation.ref.load
// CHECK: %[[BLOCKING_DELAY:.*]] = simulation.time.scale
// CHECK: simulation.suspend.delay %[[BLOCKING_DELAY]] to ^[[COMMIT:bb[0-9]+]](%[[BLOCKING_RHS]] : !simulation.logic<1>)
// CHECK: ^[[COMMIT]](%[[COMMIT_RHS:.*]]: !simulation.logic<1>)
// CHECK: simulation.ref.load
// CHECK: simulation.ref.array_element
// CHECK: simulation.ref.store %[[COMMIT_RHS]]

// A timed nonblocking assignment captures its destination and value at
// encounter time and queues the update without suspending the caller.
// CHECK: %[[NBA_DELAY:.*]] = simulation.time.scale
// CHECK: %[[NBA_DEST:.*]] = simulation.ref.array_element
// CHECK: simulation.nba.enqueue {{%.*}} to %[[NBA_DEST]] after %[[NBA_DELAY]]
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: talos.sv.
