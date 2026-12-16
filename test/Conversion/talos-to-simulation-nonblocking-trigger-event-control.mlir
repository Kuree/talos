// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 15.5.1: `->>` with an event control does not block the
// caller; once the control occurs, the event is triggered in the NBA region.
// A repeat count is evaluated when the statement executes (9.4.5).
//
// module top;
//   event e; bit clk;
//   initial begin
//     ->> @(posedge clk) e;
//     ->> repeat(2) @(posedge clk) e;
//   end
// endmodule

// CHECK-LABEL: simulation.func private @unit_0.$nba_event.
// CHECK-SAME: %arg1: !simulation.event
// CHECK: simulation.suspend.edge posedge %arg2 to ^[[FIRE:bb[0-9]+]]
// CHECK: ^[[FIRE]]:
// CHECK-NEXT: simulation.event.trigger %arg1 nonblocking = true

// CHECK-LABEL: simulation.func private @unit_0.$nba_event.
// CHECK-SAME: %arg1: !simulation.event
// CHECK-SAME: %arg2: i64
// CHECK: simulation.event.trigger %arg1 nonblocking = true
// CHECK: simulation.suspend.clock_set %arg3, %{{.+}} conditions 0 edges [1] indices [-1] site [[SITE:[0-9]+]] to ^{{bb[0-9]+}} <{repeat_event}>
// CHECK: simulation.assert.clock_occurrence.consume %arg0 site [[SITE]]

// The caller only spawns the deferred triggers.
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[TWO:.+]] = arith.constant 2 : i64
// CHECK-NEXT: simulation.spawn @unit_0.$nba_event.{{[0-9]+}}(%arg0, %arg2, %arg1)
// CHECK-NEXT: simulation.spawn @unit_0.$nba_event.{{[0-9]+}}(%arg0, %arg2, %[[TWO]], %arg1)
// CHECK-NEXT: simulation.return

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 5 : i64, semantic_type = !talos.event}> {
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.event_trigger <{has_timing_control = true, is_nonblocking = true, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.e, semantic_type = !talos.event}> attributes {is_signed = false} {
                }
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.event_trigger <{has_timing_control = true, is_nonblocking = true, node_id = 14 : i64}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.e, semantic_type = !talos.event}> attributes {is_signed = false} {
                }
                talos.sv.timing.repeated_event <{node_id = 16 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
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

