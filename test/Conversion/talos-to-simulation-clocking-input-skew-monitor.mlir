// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A clocking input with a positive skew samples the value at the Postponed
// region of the time step skew before the clocking event (IEEE 1800-2023
// 14.13). For the clocking events before skew, which sample before time zero,
// the monitor that delays the input publishes the default value of the type,
// and then the value it reads before its first wait too: a change made before
// that wait, such as a continuous assignment's at time zero, wakes no wait.
//
//   module top;
//     bit clk, d;
//     clocking cb @(posedge clk); input #2 d; endclocking
//     initial @(cb) $display("%b", cb.d);
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.$clocking_input_delay.{{[0-9]+}}(
// CHECK-NOT: simulation.assert.sampled_read
// CHECK: %[[DEFAULT:.*]] = arith.constant false
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[DEFAULT]]
// CHECK-NEXT: cf.br ^[[CHANGED:bb[0-9]+]]
// CHECK: ^[[CHANGED]]:
// CHECK-NEXT: %[[CURRENT:.*]] = simulation.ref.load %arg1
// CHECK-NEXT: simulation.spawn @unit_0.$clocking_input_delay.{{[0-9]+}}.commit(%arg0, %[[CURRENT]])
// CHECK-NEXT: simulation.suspend.change %arg1 to ^[[CHANGED]]

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 5, 10, "">, source_end_column = 10 : i64, source_end_line = 5 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 5, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 6, 1, "">, source_end_column = 1 : i64, source_end_line = 6 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 6, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"t22.sv", 1, 8, "t22.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 1, 8, "t22.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 5, 10, "">, source_end_column = 10 : i64, source_end_line = 5 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 1, 1, "t22.sv", 5, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"t22.sv", 2, 7, "t22.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 2, 7, "t22.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, original_source_range = !talos.source_range<"t22.sv", 2, 12, "t22.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 2, 12, "t22.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 3, "t22.sv", 3, 54, "">, source_end_column = 54 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 3, "t22.sv", 3, 54, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 8 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 17, "t22.sv", 3, 28, "">, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 17, "t22.sv", 3, 28, "">}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 25, "t22.sv", 3, 28, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 25, "t22.sv", 3, 28, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s8.d <{direction = 0 : i32, has_input_delay = true, has_output_delay = false, hierarchical_name = "top.cb.d", input_edge = 0 : i32, lifetime = 1 : i32, name = "d", node_id = 10 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 40, "t22.sv", 3, 41, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 41 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 40, "t22.sv", 3, 41, "">}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 40, "t22.sv", 3, 41, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 41 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 40, "t22.sv", 3, 41, "">}> attributes {is_signed = false} {
            }
            talos.sv.timing.delay <{node_id = 12 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 37, "t22.sv", 3, 39, "">, source_end_column = 39 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 37, "t22.sv", 3, 39, "">}> {
              talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 13 : i64, original_source_range = !talos.source_range<"t22.sv", 3, 38, "t22.sv", 3, 39, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 39 : i64, source_end_line = 3 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 3, 38, "t22.sv", 3, 39, "">}> attributes {is_signed = true} {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 14 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 3, "t22.sv", 4, 38, "">, procedure_kind = 0 : i32, source_end_column = 38 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 3, "t22.sv", 4, 38, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 15 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 11, "t22.sv", 4, 38, "">, source_end_column = 38 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 11, "t22.sv", 4, 38, "">}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 16 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 13, "t22.sv", 4, 15, "">, source_end_column = 15 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 13, "t22.sv", 4, 15, "">}> {
              talos.sv.expression.arbitrary_symbol <{node_id = 17 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 13, "t22.sv", 4, 15, "">, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb, semantic_type = !talos.void, source_end_column = 15 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 13, "t22.sv", 4, 15, "">}> attributes {clocking_block_event, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, is_signed = false} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 18 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 17, "t22.sv", 4, 38, "">, source_end_column = 38 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 17, "t22.sv", 4, 38, "">}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 17, "t22.sv", 4, 37, "">, semantic_type = !talos.void, source_end_column = 37 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 17, "t22.sv", 4, 37, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "%b", node_id = 20 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 26, "t22.sv", 4, 30, "">, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 30 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 26, "t22.sv", 4, 30, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 21 : i64, original_source_range = !talos.source_range<"t22.sv", 4, 32, "t22.sv", 4, 36, "">, referenced_path = "top.cb.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.cb::@s8.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 36 : i64, source_end_line = 4 : i64, source_file = "t22.sv", source_range = !talos.source_range<"t22.sv", 4, 32, "t22.sv", 4, 36, "">}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_delay = "2", clocking_input_skew_delay_is_real = false, clocking_input_skew_edge = 0 : i32, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.d", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

