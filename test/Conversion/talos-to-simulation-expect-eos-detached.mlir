// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The end-of-simulation coordinator of an expect statement runs only at the
// end of simulation. It is no thread of the program whose thread executes
// expect, which ends without waiting for it (IEEE 1800-2023 16.17, 24.3), so
// the coordinator is detached.
//
//   module top;
//     bit clk;
//     initial #1 clk=1;
//     program p;
//       initial expect (@(posedge clk) 1'b1) $display("completed");
//     endprogram
//     initial #8 $display("late");
//   endmodule

// CHECK: simulation.spawn @[[EOS:unit_2\.fork\.[0-9.]+\$expect_eos\.[0-9]+]](
// CHECK: simulation.func private @[[EOS]](
// CHECK-SAME: attributes {schedule.detached_controls, schedule.no_random_stream, simulation.expect_eos_coordinator

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.p <{definition_kind = 2 : i32, hierarchical_name = "top.p", name = "p", node_id = 0 : i64, original_source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 8, 10, "">, source_end_column = 10 : i64, source_end_line = 8 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 8, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 10, 1, "">, source_end_column = 1 : i64, source_end_line = 10 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 10, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r16.sv", 1, 8, "r16.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 1, 8, "r16.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 8, 10, "">, source_end_column = 10 : i64, source_end_line = 8 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 1, 1, "r16.sv", 8, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"r16.sv", 2, 7, "r16.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 2, 7, "r16.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 3, "r16.sv", 3, 20, "">, procedure_kind = 0 : i32, source_end_column = 20 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 3, "r16.sv", 3, 20, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 8 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 11, "r16.sv", 3, 20, "">, source_end_column = 20 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 11, "r16.sv", 3, 20, "">}> {
            talos.sv.timing.delay <{node_id = 9 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 11, "r16.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 11, "r16.sv", 3, 13, "">}> {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 10 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 12, "r16.sv", 3, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 12, "r16.sv", 3, 13, "">}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 11 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 20, "">, source_end_column = 20 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 20, "">}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 12 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 19, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 19 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 19, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 17, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 14, "r16.sv", 3, 17, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.conversion <{node_id = 14 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 18, "r16.sv", 3, 19, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 19 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 18, "r16.sv", 3, 19, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, original_source_range = !talos.source_range<"r16.sv", 3, 18, "r16.sv", 3, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 3 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 3, 18, "r16.sv", 3, 19, "">}> attributes {is_signed = true} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 16 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 3, "r16.sv", 7, 31, "">, procedure_kind = 0 : i32, source_end_column = 31 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 3, "r16.sv", 7, 31, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 17 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 11, "r16.sv", 7, 31, "">, source_end_column = 31 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 11, "r16.sv", 7, 31, "">}> {
            talos.sv.timing.delay <{node_id = 18 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 11, "r16.sv", 7, 13, "">, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 11, "r16.sv", 7, 13, "">}> {
              talos.sv.expression.integer_literal <{constant_value = "8", is_declared_unsized = true, node_id = 19 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 12, "r16.sv", 7, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 12, "r16.sv", 7, 13, "">}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 20 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 14, "r16.sv", 7, 31, "">, source_end_column = 31 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 14, "r16.sv", 7, 31, "">}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 21 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 14, "r16.sv", 7, 30, "">, semantic_type = !talos.void, source_end_column = 30 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 14, "r16.sv", 7, 30, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s2.$root::@s4.top::@s5.top}> attributes {is_signed = false} {
                talos.sv.expression.string_literal <{constant_value = "late", node_id = 22 : i64, original_source_range = !talos.source_range<"r16.sv", 7, 23, "r16.sv", 7, 29, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 29 : i64, source_end_line = 7 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 7, 23, "r16.sv", 7, 29, "">}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s9.p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 23 : i64, original_source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">, referenced_path = "top.p", referenced_symbol = @s0.p, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">}> {
          talos.sv.symbol.instance_body @s10.p <{hierarchical_name = "top.p", name = "p", node_id = 24 : i64, original_source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 4, 3, "r16.sv", 6, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "p", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 602 : i32} {
            talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top.p", node_id = 25 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 5, "r16.sv", 5, 64, "">, procedure_kind = 0 : i32, source_end_column = 64 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 5, "r16.sv", 5, 64, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, is_procedural = true, node_id = 26 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 13, "r16.sv", 5, 64, "">, source_end_column = 64 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 13, "r16.sv", 5, 64, "">}> attributes {simulation.vpi_assertion_clock = 28 : i64, simulation.vpi_assertion_clock_origin = false} {
                talos.sv.assertion.clocking <{node_id = 27 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 21, "r16.sv", 5, 40, "">, source_end_column = 40 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 21, "r16.sv", 5, 40, "">}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 28 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 23, "r16.sv", 5, 34, "">, source_end_column = 34 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 23, "r16.sv", 5, 34, "">}> {
                    talos.sv.expression.named_value <{node_id = 29 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 31, "r16.sv", 5, 34, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 34 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 31, "r16.sv", 5, 34, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 30 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 36, "r16.sv", 5, 40, "">, repetition_is_unbounded = false, source_end_column = 40 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 36, "r16.sv", 5, 40, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 31 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 36, "r16.sv", 5, 40, "">, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 40 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 36, "r16.sv", 5, 40, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 32 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 42, "r16.sv", 5, 64, "">, source_end_column = 64 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 42, "r16.sv", 5, 64, "">}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 33 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 42, "r16.sv", 5, 63, "">, semantic_type = !talos.void, source_end_column = 63 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 42, "r16.sv", 5, 63, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s9.p::@s10.p}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "completed", node_id = 34 : i64, original_source_range = !talos.source_range<"r16.sv", 5, 51, "r16.sv", 5, 62, "">, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 62 : i64, source_end_line = 5 : i64, source_file = "r16.sv", source_range = !talos.source_range<"r16.sv", 5, 51, "r16.sv", 5, 62, "">}> attributes {is_signed = false} {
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

