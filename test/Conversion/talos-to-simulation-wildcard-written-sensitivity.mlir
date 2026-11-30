// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.wildcard_written_sensitivity <{definition_kind = 0 : i32, hierarchical_name = "wildcard_written_sensitivity", name = "wildcard_written_sensitivity", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.wildcard_written_sensitivity <{hierarchical_name = "wildcard_written_sensitivity", is_uninstantiated = false, name = "wildcard_written_sensitivity", node_id = 3 : i64, referenced_path = "wildcard_written_sensitivity", referenced_symbol = @s0.wildcard_written_sensitivity}> {
      talos.sv.symbol.instance_body @s4.wildcard_written_sensitivity <{hierarchical_name = "wildcard_written_sensitivity", name = "wildcard_written_sensitivity", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.source <{hierarchical_name = "wildcard_written_sensitivity.source", lifetime = 1 : i32, name = "source", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.scratch <{hierarchical_name = "wildcard_written_sensitivity.scratch", lifetime = 1 : i32, name = "scratch", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.destination <{hierarchical_name = "wildcard_written_sensitivity.destination", lifetime = 1 : i32, name = "destination", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "wildcard_written_sensitivity", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 9 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 10 : i64}> {
            }
            talos.sv.statement.block <{node_id = 11 : i64}> {
              talos.sv.statement.list <{node_id = 12 : i64}> {
                talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "wildcard_written_sensitivity.scratch", referenced_symbol = @s1.$root::@s3.wildcard_written_sensitivity::@s4.wildcard_written_sensitivity::@s6.scratch, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "wildcard_written_sensitivity.source", referenced_symbol = @s1.$root::@s3.wildcard_written_sensitivity::@s4.wildcard_written_sensitivity::@s5.source, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 17 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "wildcard_written_sensitivity.destination", referenced_symbol = @s1.$root::@s3.wildcard_written_sensitivity::@s4.wildcard_written_sensitivity::@s7.destination, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "wildcard_written_sensitivity.scratch", referenced_symbol = @s1.$root::@s3.wildcard_written_sensitivity::@s4.wildcard_written_sensitivity::@s6.scratch, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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

// IEEE 1800-2017 9.4.2.2 requires scratch in the implicit event expression
// because the statement reads it.  The process waits before evaluating the
// body, and its own body writes cannot activate the wait it reaches next.  The
// graph must retain the watch without adding a process-local sensitivity edge;
// a producer in another process can still activate it.
// CHECK-NOT: kind = sensitivity
// CHECK-LABEL: simulation.func private
// CHECK-SAME: entry_kind = 3 : i32
// CHECK-SAME: simulation.hierarchical_name = "wildcard_written_sensitivity"
// CHECK: simulation.suspend.any %[[SOURCE:[a-zA-Z0-9_]+]], %[[SCRATCH:[a-zA-Z0-9_]+]] edges [0, 0]
// CHECK-SAME: schedule.top_level_wildcard_wait
// CHECK: %[[VALUE:[0-9]+]] = simulation.ref.load %[[SOURCE]]
// CHECK: simulation.ref.store %[[VALUE]] to %[[SCRATCH]]
// CHECK: %[[FORWARD:[0-9]+]] = simulation.ref.load %[[SCRATCH]]
// CHECK: simulation.ref.store %[[FORWARD]] to %{{.*}}
// CHECK-NOT: talos.sv.
