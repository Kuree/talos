// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.always_comb_written_sensitivity <{definition_kind = 0 : i32, hierarchical_name = "always_comb_written_sensitivity", name = "always_comb_written_sensitivity", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.always_comb_written_sensitivity <{hierarchical_name = "always_comb_written_sensitivity", is_uninstantiated = false, name = "always_comb_written_sensitivity", node_id = 3 : i64, referenced_path = "always_comb_written_sensitivity", referenced_symbol = @s0.always_comb_written_sensitivity}> {
      talos.sv.symbol.instance_body @s4.always_comb_written_sensitivity <{hierarchical_name = "always_comb_written_sensitivity", name = "always_comb_written_sensitivity", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.source <{hierarchical_name = "always_comb_written_sensitivity.source", lifetime = 1 : i32, name = "source", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.scratch <{hierarchical_name = "always_comb_written_sensitivity.scratch", lifetime = 1 : i32, name = "scratch", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.destination <{hierarchical_name = "always_comb_written_sensitivity.destination", lifetime = 1 : i32, name = "destination", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "always_comb_written_sensitivity", node_id = 8 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 9 : i64}> {
            talos.sv.statement.list <{node_id = 10 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "always_comb_written_sensitivity.scratch", referenced_symbol = @s1.$root::@s3.always_comb_written_sensitivity::@s4.always_comb_written_sensitivity::@s6.scratch, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "always_comb_written_sensitivity.source", referenced_symbol = @s1.$root::@s3.always_comb_written_sensitivity::@s4.always_comb_written_sensitivity::@s5.source, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "always_comb_written_sensitivity.destination", referenced_symbol = @s1.$root::@s3.always_comb_written_sensitivity::@s4.always_comb_written_sensitivity::@s7.destination, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "always_comb_written_sensitivity.scratch", referenced_symbol = @s1.$root::@s3.always_comb_written_sensitivity::@s4.always_comb_written_sensitivity::@s6.scratch, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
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

// IEEE 1800-2017 9.2.2.2.1 excludes expressions written within an
// always_comb from its inferred sensitivity.  Scratch is still loaded and
// therefore remains a read effect, but only source may arm the process.
// CHECK-LABEL: simulation.func private
// CHECK-SAME: entry_kind = 4 : i32
// CHECK-SAME: simulation.hierarchical_name = "always_comb_written_sensitivity"
// CHECK: %[[VALUE:[0-9]+]] = simulation.ref.load %[[SOURCE:[a-zA-Z0-9_]+]]
// CHECK: simulation.ref.store %[[VALUE]] to %[[SCRATCH:[a-zA-Z0-9_]+]]
// CHECK: %[[FORWARD:[0-9]+]] = simulation.ref.load %[[SCRATCH]]
// CHECK: simulation.ref.store %[[FORWARD]] to %{{.*}}
// CHECK: simulation.suspend.change %[[SOURCE]]
// CHECK-NOT: simulation.suspend.change %[[SCRATCH]]
// CHECK-NOT: talos.sv.
