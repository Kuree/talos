// RUN: talos-opt %s '--lower-talos-to-sim=vpi=full opt-level=0' -verify-diagnostics -o /dev/null

// IEEE 1800-2023 38.32: the delay cells of a gate whose delays VPI may write
// start at its reflected delays, so its actor must schedule with exactly those.
// The frontend never gives such a gate other delays (path merging, which
// composes them, leaves the gate unwritable); a mismatch is an error, not a
// gate that silently loses its writability. Here the gate schedules with 3 ns
// but reflects 2 ns.
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> attributes {declared_time_precision_fs = 1000000 : i64} {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.port @s5.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s6.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.port @s7.y <{direction = 1 : i32, hierarchical_name = "top.y", name = "y", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.net @s8.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        // expected-error @below {{VPI-writable primitive must schedule with its reflected delays}}
        talos.sv.symbol.primitive_instance @s9.g <{delay_fs = array<i64: 3000000>, hierarchical_name = "top.g", name = "g", node_id = 9 : i64}> attributes {primitive_name = "buf", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_delay_banks_fs = array<i64: 1, 2000000, 2000000, 2000000>, vpi_primitive_delay_fs = array<i64: 2000000>, vpi_primitive_delay_phase = 1 : i32, vpi_primitive_enable_delay_writes} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
            talos.sv.expression.empty_argument <{node_id = 12 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
          }
          talos.sv.timing.delay <{node_id = 14 : i64}> attributes {vpi_primitive_authored_delay} {
            talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
            }
          }
        }
      }
    }
  }
}

