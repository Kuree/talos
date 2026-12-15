// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A synchronous drive is no subprocess of the thread that executes it
// (IEEE 1800-2023 9.6, 14.16, 24.3). Its helper process is detached: wait
// fork does not wait for it, and neither a disable, a kill nor the end of its
// program cancels it.
//
//   module top;
//     bit clk, q;
//     clocking cb @(posedge clk); output q; endclocking
//     initial begin @(cb); cb.q <= ##2 1; wait fork; end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.{{[0-9]+}}(
// CHECK-SAME: attributes {schedule.detached_controls

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9]+}}(
// CHECK-NEXT: simulation.suspend.children

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 5, 10, "">, source_end_column = 10 : i64, source_end_line = 5 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 5, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 6, 1, "">, source_end_column = 1 : i64, source_end_line = 6 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 6, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"tb.sv", 1, 8, "tb.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 1, 8, "tb.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 5, 10, "">, source_end_column = 10 : i64, source_end_line = 5 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 1, 1, "tb.sv", 5, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"tb.sv", 2, 7, "tb.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 2, 7, "tb.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, original_source_range = !talos.source_range<"tb.sv", 2, 12, "tb.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 2, 12, "tb.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64, original_source_range = !talos.source_range<"tb.sv", 3, 3, "tb.sv", 3, 52, "">, source_end_column = 52 : i64, source_end_line = 3 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 3, 3, "tb.sv", 3, 52, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 8 : i64, original_source_range = !talos.source_range<"tb.sv", 3, 17, "tb.sv", 3, 28, "">, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 3, 17, "tb.sv", 3, 28, "">}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, original_source_range = !talos.source_range<"tb.sv", 3, 25, "tb.sv", 3, 28, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 3, 25, "tb.sv", 3, 28, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s8.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 10 : i64, original_source_range = !talos.source_range<"tb.sv", 3, 38, "tb.sv", 3, 39, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 39 : i64, source_end_line = 3 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 3, 38, "tb.sv", 3, 39, "">}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, original_source_range = !talos.source_range<"tb.sv", 3, 38, "tb.sv", 3, 39, "">, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 39 : i64, source_end_line = 3 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 3, 38, "tb.sv", 3, 39, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 12 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 3, "tb.sv", 4, 53, "">, procedure_kind = 0 : i32, source_end_column = 53 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 3, "tb.sv", 4, 53, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 13 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 11, "tb.sv", 4, 53, "">, source_end_column = 53 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 11, "tb.sv", 4, 53, "">}> {
            talos.sv.statement.list <{node_id = 14 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 11, "tb.sv", 4, 53, "">, source_end_column = 53 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 11, "tb.sv", 4, 53, "">}> {
              talos.sv.statement.timed <{node_id = 15 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 17, "tb.sv", 4, 23, "">, source_end_column = 23 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 17, "tb.sv", 4, 23, "">}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 16 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 19, "tb.sv", 4, 21, "">, source_end_column = 21 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 19, "tb.sv", 4, 21, "">}> {
                  talos.sv.expression.arbitrary_symbol <{node_id = 17 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 19, "tb.sv", 4, 21, "">, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb, semantic_type = !talos.void, source_end_column = 21 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 19, "tb.sv", 4, 21, "">}> attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, is_signed = false} {
                  }
                }
                talos.sv.statement.empty <{node_id = 18 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 22, "tb.sv", 4, 23, "">, source_end_column = 23 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 22, "tb.sv", 4, 23, "">}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 19 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 38, "">, source_end_column = 38 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 38, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, has_timing_control = true, node_id = 20 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 37, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 37 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 37, "">}> attributes {is_signed = false} {
                  talos.sv.timing.cycle_delay <{node_id = 21 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 32, "tb.sv", 4, 35, "">, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 32, "tb.sv", 4, 35, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 22 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 34, "tb.sv", 4, 35, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 34, "tb.sv", 4, 35, "">}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 23 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 28, "">, referenced_path = "top.cb.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb::@s8.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 24, "tb.sv", 4, 28, "">}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 24 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 36, "tb.sv", 4, 37, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 37 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 36, "tb.sv", 4, 37, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 36, "tb.sv", 4, 37, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 37 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 36, "tb.sv", 4, 37, "">}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.wait_fork <{node_id = 26 : i64, original_source_range = !talos.source_range<"tb.sv", 4, 39, "tb.sv", 4, 49, "">, source_end_column = 49 : i64, source_end_line = 4 : i64, source_file = "tb.sv", source_range = !talos.source_range<"tb.sv", 4, 39, "tb.sv", 4, 49, "">}> {
              }
            }
          }
        }
      }
    }
  }
}

