// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A real is a true condition if it is not zero, and -0.0 is zero (IEEE
// 1800-2023 9.4.2.3, 12.4). So the wait evaluates it and does not look for a set
// bit in its storage.
//
//   module m;
//     bit clk;
//     real r;
//     initial @(posedge clk iff r);
//   endmodule

// CHECK-NOT: simulation.suspend.edge_iff
// CHECK: simulation.suspend.observe
// CHECK: arith.cmpf une

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "m", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "m.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "m.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "m", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 9 : i64}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "m.clk", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "m.r", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.r, semantic_type = !talos.real}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 12 : i64}> {
            }
          }
        }
      }
    }
  }
}

