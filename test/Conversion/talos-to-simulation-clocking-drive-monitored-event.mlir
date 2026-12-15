// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.10, 14.16: a zero-skew drive uses the clocking event of
// its time step. The monitor of a clocking event with iff triggers the
// clocking block event in the Observed region, and the drive helper starts in
// the Reactive region, so it asks whether that event has been triggered in
// this time step before it waits for one. Here the drive follows a level
// wait, which keeps no static record of the clocking event.
//
//   module top;
//     bit clk, en=1, ready=1, q;
//     clocking cb @(posedge clk iff en); output q; endclocking
//     initial #2 clk=1;
//     program p;
//       initial begin @(cb); wait(ready); cb.q <= 1; #1 $display("%b",q); end
//     endprogram
//   endmodule

// CHECK-LABEL: simulation.func private @unit_4.$clocking_output.43(
// CHECK: %[[OCCURRED:.+]] = simulation.event.triggered %arg2
// CHECK-NEXT: cf.cond_br %[[OCCURRED]], ^[[DRIVE:bb[0-9]+]], ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.event %arg2 to ^[[DRIVE]]
// CHECK: ^[[DRIVE]]:
// CHECK: simulation.nba.enqueue

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.p <{definition_kind = 2 : i32, hierarchical_name = "top.p", name = "p", node_id = 0 : i64, original_source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 8, 10, "">, source_end_column = 10 : i64, source_end_line = 8 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 8, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 10, 1, "">, source_end_column = 1 : i64, source_end_line = 10 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 10, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r29.sv", 1, 8, "r29.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 1, 8, "r29.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 8, 10, "">, source_end_column = 10 : i64, source_end_line = 8 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 1, 1, "r29.sv", 8, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 7, "r29.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 7, "r29.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s7.en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 7 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 12, "r29.sv", 2, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 12, "r29.sv", 2, 16, "">}> {
          talos.sv.expression.conversion <{node_id = 8 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 15, "r29.sv", 2, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 15, "r29.sv", 2, 16, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 9 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 15, "r29.sv", 2, 16, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 16 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 15, "r29.sv", 2, 16, "">}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.variable @s8.ready <{hierarchical_name = "top.ready", lifetime = 1 : i32, name = "ready", node_id = 10 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 18, "r29.sv", 2, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 18, "r29.sv", 2, 25, "">}> {
          talos.sv.expression.conversion <{node_id = 11 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 24, "r29.sv", 2, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 24, "r29.sv", 2, 25, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 24, "r29.sv", 2, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 24, "r29.sv", 2, 25, "">}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.variable @s9.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 13 : i64, original_source_range = !talos.source_range<"r29.sv", 2, 27, "r29.sv", 2, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 2 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 2, 27, "r29.sv", 2, 28, "">}> {
        }
        talos.sv.symbol.clocking_block @s10.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 14 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 3, "r29.sv", 3, 59, "">, source_end_column = 59 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 3, "r29.sv", 3, 59, "">}> attributes {clocking_event_monitor} {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 15 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 17, "r29.sv", 3, 35, "">, source_end_column = 35 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 17, "r29.sv", 3, 35, "">}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 25, "r29.sv", 3, 28, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 25, "r29.sv", 3, 28, "">}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 33, "r29.sv", 3, 35, "">, referenced_path = "top.en", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 33, "r29.sv", 3, 35, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s11.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 18 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 45, "r29.sv", 3, 46, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 46 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 45, "r29.sv", 3, 46, "">}> {
            talos.sv.expression.named_value <{node_id = 19 : i64, original_source_range = !talos.source_range<"r29.sv", 3, 45, "r29.sv", 3, 46, "">, referenced_path = "top.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 46 : i64, source_end_line = 3 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 3, 45, "r29.sv", 3, 46, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 20 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 3, "r29.sv", 4, 20, "">, procedure_kind = 0 : i32, source_end_column = 20 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 3, "r29.sv", 4, 20, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 21 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 11, "r29.sv", 4, 20, "">, source_end_column = 20 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 11, "r29.sv", 4, 20, "">}> {
            talos.sv.timing.delay <{node_id = 22 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 11, "r29.sv", 4, 13, "">, source_end_column = 13 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 11, "r29.sv", 4, 13, "">}> {
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 23 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 12, "r29.sv", 4, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 12, "r29.sv", 4, 13, "">}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 24 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 20, "">, source_end_column = 20 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 20, "">}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 19, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 19 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 19, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 26 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 17, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 14, "r29.sv", 4, 17, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.conversion <{node_id = 27 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 18, "r29.sv", 4, 19, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 19 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 18, "r29.sv", 4, 19, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 28 : i64, original_source_range = !talos.source_range<"r29.sv", 4, 18, "r29.sv", 4, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 4 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 4, 18, "r29.sv", 4, 19, "">}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s13.p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 29 : i64, original_source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">, referenced_path = "top.p", referenced_symbol = @s0.p, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">}> {
          talos.sv.symbol.instance_body @s14.p <{hierarchical_name = "top.p", name = "p", node_id = 30 : i64, original_source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 5, 3, "r29.sv", 7, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "p", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 602 : i32} {
            talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top.p", node_id = 31 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 5, "r29.sv", 6, 74, "">, procedure_kind = 0 : i32, source_end_column = 74 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 5, "r29.sv", 6, 74, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.block <{node_id = 32 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 13, "r29.sv", 6, 74, "">, source_end_column = 74 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 13, "r29.sv", 6, 74, "">}> {
                talos.sv.statement.list <{node_id = 33 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 13, "r29.sv", 6, 74, "">, source_end_column = 74 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 13, "r29.sv", 6, 74, "">}> {
                  talos.sv.statement.timed <{node_id = 34 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 19, "r29.sv", 6, 25, "">, source_end_column = 25 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 19, "r29.sv", 6, 25, "">}> {
                    talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 35 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 21, "r29.sv", 6, 23, "">, source_end_column = 23 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 21, "r29.sv", 6, 23, "">}> {
                      talos.sv.expression.arbitrary_symbol <{node_id = 36 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 21, "r29.sv", 6, 23, "">, referenced_path = "top.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.cb, semantic_type = !talos.void, source_end_column = 23 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 21, "r29.sv", 6, 23, "">}> attributes {clocking_block_event, clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_raw_edge = 1 : i32, clocking_event_raw_path = "top.clk", clocking_event_raw_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s10.cb, is_signed = false} {
                      }
                    }
                    talos.sv.statement.empty <{node_id = 37 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 24, "r29.sv", 6, 25, "">, source_end_column = 25 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 24, "r29.sv", 6, 25, "">}> {
                    }
                  }
                  talos.sv.statement.wait <{node_id = 38 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 26, "r29.sv", 6, 38, "">, source_end_column = 38 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 26, "r29.sv", 6, 38, "">}> {
                    talos.sv.expression.named_value <{node_id = 39 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 31, "r29.sv", 6, 36, "">, referenced_path = "top.ready", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.ready, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 36 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 31, "r29.sv", 6, 36, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.statement.empty <{node_id = 40 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 37, "r29.sv", 6, 38, "">, source_end_column = 38 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 37, "r29.sv", 6, 38, "">}> {
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 41 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 49, "">, source_end_column = 49 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 49, "">}> {
                    talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 42 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 48, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 48 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 48, "">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 43 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 43, "">, referenced_path = "top.cb.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.cb::@s11.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 43 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 39, "r29.sv", 6, 43, "">}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_raw_edge = 1 : i32, clocking_event_raw_path = "top.clk", clocking_event_raw_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s10.cb, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s2.$root::@s4.top::@s5.top::@s9.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                      }
                      talos.sv.expression.conversion <{node_id = 44 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 47, "r29.sv", 6, 48, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 48 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 47, "r29.sv", 6, 48, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 45 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 47, "r29.sv", 6, 48, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 48 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 47, "r29.sv", 6, 48, "">}> attributes {is_signed = true} {
                        }
                      }
                    }
                  }
                  talos.sv.statement.timed <{node_id = 46 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 50, "r29.sv", 6, 70, "">, source_end_column = 70 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 50, "r29.sv", 6, 70, "">}> {
                    talos.sv.timing.delay <{node_id = 47 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 50, "r29.sv", 6, 52, "">, source_end_column = 52 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 50, "r29.sv", 6, 52, "">}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 48 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 51, "r29.sv", 6, 52, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 52 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 51, "r29.sv", 6, 52, "">}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 49 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 53, "r29.sv", 6, 70, "">, source_end_column = 70 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 53, "r29.sv", 6, 70, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 50 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 53, "r29.sv", 6, 69, "">, semantic_type = !talos.void, source_end_column = 69 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 53, "r29.sv", 6, 69, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s13.p::@s14.p}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "%b", node_id = 51 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 62, "r29.sv", 6, 66, "">, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 66 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 62, "r29.sv", 6, 66, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.named_value <{node_id = 52 : i64, original_source_range = !talos.source_range<"r29.sv", 6, 67, "r29.sv", 6, 68, "">, referenced_path = "top.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 68 : i64, source_end_line = 6 : i64, source_file = "r29.sv", source_range = !talos.source_range<"r29.sv", 6, 67, "r29.sv", 6, 68, "">}> attributes {is_signed = false} {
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
  }
}

