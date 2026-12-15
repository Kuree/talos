// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.11: a ##0 on the right-hand side of a synchronous drive
// has no effect, so the drive uses the clocking event of its time step like
// one without a cycle delay (14.16). After a level wait no static record of
// that event is left, and the drive helper asks the runtime whether the clock
// had the edge in this time step before it waits for one.
//
//   module top;
//     bit clk, ready = 1;
//     logic q = 0;
//     default clocking cb @(posedge clk); output q; endclocking
//     initial begin ##1; wait(ready) cb.q <= ##0 1; end
//   endmodule

// CHECK: simulation.clocking_output.track posedge
// CHECK-LABEL: simulation.func private @unit_2.$clocking_output.31(
// CHECK: %[[CURRENT:.+]] = simulation.clocking_output.current posedge %arg2 width 1 descriptors [0]
// CHECK-NEXT: cf.cond_br %[[CURRENT]], ^[[DRIVE:bb[0-9]+]], ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.edge posedge %arg2 to ^[[DRIVE]]
// CHECK: ^[[DRIVE]]:
// CHECK: simulation.nba.enqueue

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 6, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 7, 1, "">, source_end_column = 1 : i64, source_end_line = 7 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 7, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"t1.sv", 1, 8, "t1.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 1, 8, "t1.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 1, 1, "t1.sv", 6, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_default_clocking = @s1.$root::@s3.top::@s4.top::@s8.cb, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"t1.sv", 2, 7, "t1.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 2, 7, "t1.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.ready <{hierarchical_name = "top.ready", lifetime = 1 : i32, name = "ready", node_id = 6 : i64, original_source_range = !talos.source_range<"t1.sv", 2, 12, "t1.sv", 2, 21, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 2 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 2, 12, "t1.sv", 2, 21, "">}> {
          talos.sv.expression.conversion <{node_id = 7 : i64, original_source_range = !talos.source_range<"t1.sv", 2, 20, "t1.sv", 2, 21, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 2 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 2, 20, "t1.sv", 2, 21, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 8 : i64, original_source_range = !talos.source_range<"t1.sv", 2, 20, "t1.sv", 2, 21, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 21 : i64, source_end_line = 2 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 2, 20, "t1.sv", 2, 21, "">}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.variable @s7.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 9 : i64, original_source_range = !talos.source_range<"t1.sv", 3, 9, "t1.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 3, 9, "t1.sv", 3, 14, "">}> {
          talos.sv.expression.conversion <{node_id = 10 : i64, original_source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
            talos.sv.expression.conversion <{node_id = 11 : i64, original_source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">}> attributes {folded_constant = "0", is_implicit = true, is_signed = true} {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 12 : i64, original_source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 3, 13, "t1.sv", 3, 14, "">}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = true, is_global = false, name = "cb", node_id = 13 : i64, original_source_range = !talos.source_range<"t1.sv", 4, 3, "t1.sv", 4, 60, "">, source_end_column = 60 : i64, source_end_line = 4 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 4, 3, "t1.sv", 4, 60, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 14 : i64, original_source_range = !talos.source_range<"t1.sv", 4, 25, "t1.sv", 4, 36, "">, source_end_column = 36 : i64, source_end_line = 4 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 4, 25, "t1.sv", 4, 36, "">}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, original_source_range = !talos.source_range<"t1.sv", 4, 33, "t1.sv", 4, 36, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 36 : i64, source_end_line = 4 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 4, 33, "t1.sv", 4, 36, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s9.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 16 : i64, original_source_range = !talos.source_range<"t1.sv", 4, 46, "t1.sv", 4, 47, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 47 : i64, source_end_line = 4 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 4, 46, "t1.sv", 4, 47, "">}> {
            talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"t1.sv", 4, 46, "t1.sv", 4, 47, "">, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 47 : i64, source_end_line = 4 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 4, 46, "t1.sv", 4, 47, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 18 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 3, "t1.sv", 5, 52, "">, procedure_kind = 0 : i32, source_end_column = 52 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 3, "t1.sv", 5, 52, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 19 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 11, "t1.sv", 5, 52, "">, source_end_column = 52 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 11, "t1.sv", 5, 52, "">}> {
            talos.sv.statement.list <{node_id = 20 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 11, "t1.sv", 5, 52, "">, source_end_column = 52 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 11, "t1.sv", 5, 52, "">}> {
              talos.sv.statement.timed <{node_id = 21 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 17, "t1.sv", 5, 21, "">, source_end_column = 21 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 17, "t1.sv", 5, 21, "">}> {
                talos.sv.timing.cycle_delay <{node_id = 22 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 17, "t1.sv", 5, 20, "">, source_end_column = 20 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 17, "t1.sv", 5, 20, "">}> attributes {clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 23 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 19, "t1.sv", 5, 20, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 20 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 19, "t1.sv", 5, 20, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 24 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 20, "t1.sv", 5, 21, "">, source_end_column = 21 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 20, "t1.sv", 5, 21, "">}> {
                }
              }
              talos.sv.statement.wait <{node_id = 25 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 22, "t1.sv", 5, 48, "">, source_end_column = 48 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 22, "t1.sv", 5, 48, "">}> {
                talos.sv.expression.named_value <{node_id = 26 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 27, "t1.sv", 5, 32, "">, referenced_path = "top.ready", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.ready, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 27, "t1.sv", 5, 32, "">}> attributes {is_signed = false} {
                }
                talos.sv.statement.expression_statement <{node_id = 27 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 48, "">, source_end_column = 48 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 48, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 28 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 47, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 47, "">}> attributes {is_signed = false} {
                    talos.sv.timing.cycle_delay <{node_id = 29 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 42, "t1.sv", 5, 45, "">, source_end_column = 45 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 42, "t1.sv", 5, 45, "">}> {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 30 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 44, "t1.sv", 5, 45, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 45 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 44, "t1.sv", 5, 45, "">}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.expression.named_value <{node_id = 31 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 38, "">, referenced_path = "top.cb.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 38 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 34, "t1.sv", 5, 38, "">}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 32 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.conversion <{node_id = 33 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 34 : i64, original_source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "t1.sv", source_range = !talos.source_range<"t1.sv", 5, 46, "t1.sv", 5, 47, "">}> attributes {is_signed = true} {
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

