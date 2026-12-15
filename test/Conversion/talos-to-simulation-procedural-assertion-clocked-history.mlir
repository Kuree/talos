// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.9.3, 16.14.6: a value change function compares with the
// sampled value at the most recent prior tick of its clock. A procedural
// concurrent assertion is attempted by a process of its own on the ticks its
// procedure reaches, so its history comes from a sampler that records every
// tick of the clock, never from a ring of the attempt itself.
//
//   module top;
//     bit clk, d, rst = 0;
//     always @(posedge clk) begin
//       assert property ($stable(d)) $display("yes %0t", $time); else $display("no %0t", $time);
//     end
//     initial begin
//       #1 clk=1; #1 clk=0; d=1;
//       #1 clk=1; #1 clk=0;
//       #1 clk=1; #1 clk=0; d=0;
//       #1 clk=1; #1 clk=0;
//     end
//   endmodule

// CHECK: simulation.spawn @[[SAMPLER:unit_1.fork.15.0.48.\$clocked_sample.[0-9]+]](
// CHECK: simulation.func private @[[SAMPLER]](
// CHECK: simulation.suspend.edge posedge %arg2
// CHECK: %[[SAMPLE:.+]] = simulation.assert.sampled_read %arg0 from %arg1
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[SAMPLE]] gate %{{.+}} id [[ID:[0-9]+]] depth 1
// CHECK-LABEL: simulation.func private @unit_1.fork.15.0.48(
// CHECK-NOT: simulation.assert.sampled_history
// CHECK: simulation.assert.clocked_sample_read %arg0 id [[ID]] depth 1 age 0
// CHECK-NOT: simulation.assert.sampled_history
// CHECK: simulation.return

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 12, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 17, 1, "">, source_end_column = 1 : i64, source_end_line = 17 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 17, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"v1.sv", 1, 8, "v1.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 1, 8, "v1.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 1, 1, "v1.sv", 12, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"v1.sv", 2, 7, "v1.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 2, 7, "v1.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, original_source_range = !talos.source_range<"v1.sv", 2, 12, "v1.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 2, 12, "v1.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.variable @s7.rst <{hierarchical_name = "top.rst", lifetime = 1 : i32, name = "rst", node_id = 7 : i64, original_source_range = !talos.source_range<"v1.sv", 2, 15, "v1.sv", 2, 22, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 22 : i64, source_end_line = 2 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 2, 15, "v1.sv", 2, 22, "">}> {
          talos.sv.expression.conversion <{node_id = 8 : i64, original_source_range = !talos.source_range<"v1.sv", 2, 21, "v1.sv", 2, 22, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 22 : i64, source_end_line = 2 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 2, 21, "v1.sv", 2, 22, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 9 : i64, original_source_range = !talos.source_range<"v1.sv", 2, 21, "v1.sv", 2, 22, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 22 : i64, source_end_line = 2 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 2, 21, "v1.sv", 2, 22, "">}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 10 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 3, "v1.sv", 5, 6, "">, procedure_kind = 2 : i32, source_end_column = 6 : i64, source_end_line = 5 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 3, "v1.sv", 5, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 11 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 10, "v1.sv", 5, 6, "">, source_end_column = 6 : i64, source_end_line = 5 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 10, "v1.sv", 5, 6, "">}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 12, "v1.sv", 3, 23, "">, source_end_column = 23 : i64, source_end_line = 3 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 12, "v1.sv", 3, 23, "">}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 20, "v1.sv", 3, 23, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 3 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 20, "v1.sv", 3, 23, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.block <{node_id = 14 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 5, "v1.sv", 4, 94, "">, source_end_column = 94 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 5, "v1.sv", 4, 94, "">}> {
              talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_contextual_clock = true, has_default_disable = false, has_fail_action = true, has_pass_action = true, is_procedural = true, node_id = 15 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 5, "v1.sv", 4, 94, "">, source_end_column = 94 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 5, "v1.sv", 4, 94, "">, starts_on_current_clock = true}> attributes {simulation.vpi_assertion_clock = 16 : i64, simulation.vpi_assertion_clock_inferred = true, simulation.vpi_assertion_clock_origin = true} {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 16 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 12, "v1.sv", 3, 23, "">, source_end_column = 23 : i64, source_end_line = 3 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 12, "v1.sv", 3, 23, "">}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"v1.sv", 3, 20, "v1.sv", 3, 23, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 3 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 3, 20, "v1.sv", 3, 23, "">}> attributes {is_signed = false} {
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 18 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 23, "v1.sv", 4, 33, "">, repetition_is_unbounded = false, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 23, "v1.sv", 4, 33, "">}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$stable", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 19 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 23, "v1.sv", 4, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 23, "v1.sv", 4, 33, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 31, "v1.sv", 4, 32, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 31, "v1.sv", 4, 32, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 21 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 35, "v1.sv", 4, 62, "">, source_end_column = 62 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 35, "v1.sv", 4, 62, "">}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 22 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 35, "v1.sv", 4, 61, "">, semantic_type = !talos.void, source_end_column = 61 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 35, "v1.sv", 4, 61, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "yes %0t", node_id = 23 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 44, "v1.sv", 4, 53, "">, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 53 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 44, "v1.sv", 4, 53, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 55, "v1.sv", 4, 60, "">, semantic_type = !talos.time, source_end_column = 60 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 55, "v1.sv", 4, 60, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 25 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 68, "v1.sv", 4, 94, "">, source_end_column = 94 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 68, "v1.sv", 4, 94, "">}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 26 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 68, "v1.sv", 4, 93, "">, semantic_type = !talos.void, source_end_column = 93 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 68, "v1.sv", 4, 93, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "no %0t", node_id = 27 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 77, "v1.sv", 4, 85, "">, semantic_type = !talos.ranged_packed_array<47 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 85 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 77, "v1.sv", 4, 85, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, original_source_range = !talos.source_range<"v1.sv", 4, 87, "v1.sv", 4, 92, "">, semantic_type = !talos.time, source_end_column = 92 : i64, source_end_line = 4 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 4, 87, "v1.sv", 4, 92, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 29 : i64, original_source_range = !talos.source_range<"v1.sv", 6, 3, "v1.sv", 11, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 6, 3, "v1.sv", 11, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 30 : i64, original_source_range = !talos.source_range<"v1.sv", 6, 11, "v1.sv", 11, 6, "">, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 6, 11, "v1.sv", 11, 6, "">}> {
            talos.sv.statement.list <{node_id = 31 : i64, original_source_range = !talos.source_range<"v1.sv", 6, 11, "v1.sv", 11, 6, "">, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 6, 11, "v1.sv", 11, 6, "">}> {
              talos.sv.statement.timed <{node_id = 32 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 5, "v1.sv", 7, 14, "">, source_end_column = 14 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 5, "v1.sv", 7, 14, "">}> {
                talos.sv.timing.delay <{node_id = 33 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 5, "v1.sv", 7, 7, "">, source_end_column = 7 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 5, "v1.sv", 7, 7, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 34 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 6, "v1.sv", 7, 7, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 7 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 6, "v1.sv", 7, 7, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 35 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 14, "">, source_end_column = 14 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 14, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 13, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 37 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 11, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 8, "v1.sv", 7, 11, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 38 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 12, "v1.sv", 7, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 12, "v1.sv", 7, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 39 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 12, "v1.sv", 7, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 12, "v1.sv", 7, 13, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 40 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 15, "v1.sv", 7, 24, "">, source_end_column = 24 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 15, "v1.sv", 7, 24, "">}> {
                talos.sv.timing.delay <{node_id = 41 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 15, "v1.sv", 7, 17, "">, source_end_column = 17 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 15, "v1.sv", 7, 17, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 42 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 16, "v1.sv", 7, 17, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 17 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 16, "v1.sv", 7, 17, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 43 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 24, "">, source_end_column = 24 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 24, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 44 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 23, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 45 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 21, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 18, "v1.sv", 7, 21, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 46 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 22, "v1.sv", 7, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 22, "v1.sv", 7, 23, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 47 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 22, "v1.sv", 7, 23, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 23 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 22, "v1.sv", 7, 23, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 48 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 29, "">, source_end_column = 29 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 29, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 28, "">}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 50 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 26, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 25, "v1.sv", 7, 26, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 51 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 27, "v1.sv", 7, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 27, "v1.sv", 7, 28, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 52 : i64, original_source_range = !talos.source_range<"v1.sv", 7, 27, "v1.sv", 7, 28, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 28 : i64, source_end_line = 7 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 7, 27, "v1.sv", 7, 28, "">}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 53 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 5, "v1.sv", 8, 14, "">, source_end_column = 14 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 5, "v1.sv", 8, 14, "">}> {
                talos.sv.timing.delay <{node_id = 54 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 5, "v1.sv", 8, 7, "">, source_end_column = 7 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 5, "v1.sv", 8, 7, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 55 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 6, "v1.sv", 8, 7, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 7 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 6, "v1.sv", 8, 7, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 56 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 14, "">, source_end_column = 14 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 14, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 13, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 58 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 11, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 8, "v1.sv", 8, 11, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 59 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 12, "v1.sv", 8, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 12, "v1.sv", 8, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 60 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 12, "v1.sv", 8, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 12, "v1.sv", 8, 13, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 61 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 15, "v1.sv", 8, 24, "">, source_end_column = 24 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 15, "v1.sv", 8, 24, "">}> {
                talos.sv.timing.delay <{node_id = 62 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 15, "v1.sv", 8, 17, "">, source_end_column = 17 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 15, "v1.sv", 8, 17, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 63 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 16, "v1.sv", 8, 17, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 17 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 16, "v1.sv", 8, 17, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 64 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 24, "">, source_end_column = 24 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 24, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 23, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 66 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 21, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 18, "v1.sv", 8, 21, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 67 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 22, "v1.sv", 8, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 22, "v1.sv", 8, 23, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 68 : i64, original_source_range = !talos.source_range<"v1.sv", 8, 22, "v1.sv", 8, 23, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 8, 22, "v1.sv", 8, 23, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 69 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 5, "v1.sv", 9, 14, "">, source_end_column = 14 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 5, "v1.sv", 9, 14, "">}> {
                talos.sv.timing.delay <{node_id = 70 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 5, "v1.sv", 9, 7, "">, source_end_column = 7 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 5, "v1.sv", 9, 7, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 71 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 6, "v1.sv", 9, 7, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 7 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 6, "v1.sv", 9, 7, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 72 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 14, "">, source_end_column = 14 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 14, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 13, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 74 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 11, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 8, "v1.sv", 9, 11, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 75 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 12, "v1.sv", 9, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 12, "v1.sv", 9, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 76 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 12, "v1.sv", 9, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 12, "v1.sv", 9, 13, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 77 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 15, "v1.sv", 9, 24, "">, source_end_column = 24 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 15, "v1.sv", 9, 24, "">}> {
                talos.sv.timing.delay <{node_id = 78 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 15, "v1.sv", 9, 17, "">, source_end_column = 17 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 15, "v1.sv", 9, 17, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 79 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 16, "v1.sv", 9, 17, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 17 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 16, "v1.sv", 9, 17, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 80 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 24, "">, source_end_column = 24 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 24, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 81 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 23, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 82 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 21, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 18, "v1.sv", 9, 21, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 83 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 22, "v1.sv", 9, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 22, "v1.sv", 9, 23, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 84 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 22, "v1.sv", 9, 23, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 23 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 22, "v1.sv", 9, 23, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 85 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 29, "">, source_end_column = 29 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 29, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 86 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 28, "">}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 87 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 26, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 25, "v1.sv", 9, 26, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 88 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 27, "v1.sv", 9, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 27, "v1.sv", 9, 28, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 89 : i64, original_source_range = !talos.source_range<"v1.sv", 9, 27, "v1.sv", 9, 28, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 28 : i64, source_end_line = 9 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 9, 27, "v1.sv", 9, 28, "">}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 90 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 5, "v1.sv", 10, 14, "">, source_end_column = 14 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 5, "v1.sv", 10, 14, "">}> {
                talos.sv.timing.delay <{node_id = 91 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 5, "v1.sv", 10, 7, "">, source_end_column = 7 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 5, "v1.sv", 10, 7, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 92 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 6, "v1.sv", 10, 7, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 7 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 6, "v1.sv", 10, 7, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 93 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 14, "">, source_end_column = 14 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 14, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 94 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 13, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 95 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 11, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 8, "v1.sv", 10, 11, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 96 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 12, "v1.sv", 10, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 12, "v1.sv", 10, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 97 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 12, "v1.sv", 10, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 12, "v1.sv", 10, 13, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 98 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 15, "v1.sv", 10, 24, "">, source_end_column = 24 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 15, "v1.sv", 10, 24, "">}> {
                talos.sv.timing.delay <{node_id = 99 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 15, "v1.sv", 10, 17, "">, source_end_column = 17 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 15, "v1.sv", 10, 17, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 100 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 16, "v1.sv", 10, 17, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 17 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 16, "v1.sv", 10, 17, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 101 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 24, "">, source_end_column = 24 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 24, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 102 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 23, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 103 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 21, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 18, "v1.sv", 10, 21, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 104 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 22, "v1.sv", 10, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 22, "v1.sv", 10, 23, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 105 : i64, original_source_range = !talos.source_range<"v1.sv", 10, 22, "v1.sv", 10, 23, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "v1.sv", source_range = !talos.source_range<"v1.sv", 10, 22, "v1.sv", 10, 23, "">}> attributes {is_signed = true} {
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

