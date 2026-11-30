// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.simulation_program_domain <{definition_kind = 2 : i32, hierarchical_name = "simulation_program_domain", name = "simulation_program_domain", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.simulation_program_domain <{hierarchical_name = "simulation_program_domain", is_uninstantiated = false, name = "simulation_program_domain", node_id = 3 : i64, referenced_path = "simulation_program_domain", referenced_symbol = @s0.simulation_program_domain}> {
      talos.sv.symbol.instance_body @s4.simulation_program_domain <{hierarchical_name = "simulation_program_domain", name = "simulation_program_domain", node_id = 4 : i64}> {
        talos.sv.symbol.procedural_block @s5 <{hierarchical_name = "simulation_program_domain", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 6 : i64}> {
            talos.sv.timing.delay <{node_id = 7 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
            talos.sv.statement.empty <{node_id = 9 : i64}> {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.func private @unit_{{.*}} <{
// CHECK-SAME: domain = 1 : i32
// CHECK-SAME: home_region = 10 : i32
// CHECK-NOT: talos.sv.
