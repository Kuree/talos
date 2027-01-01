// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A named block, or a label, around an expect statement is a block that a
// disable ends (IEEE 1800-2023 9.3.5, 16.17): the thread that executes expect
// waits inside it. Only a concurrent assertion's label names the assertion
// without a block.
//
//   module top;
//     bit clk;
//     initial begin
//       fork
//         begin
//           begin : blk
//             expect (@(posedge clk) 1'b1) $display("pass %0d", $time);
//             else $display("fail %0d", $time);
//           end
//           $display("out %0d", $time);
//         end
//         #1 disable blk;
//       join
//       $display("joined %0d", $time);
//     end
//     initial begin #3 clk=1; #2 $display("end %0d", $time); end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.fork.10.0.0(
// CHECK: %[[BLOCK:.+]] = simulation.control.enter 1
// CHECK-NEXT: simulation.control.boundary %[[BLOCK]] resume
// CHECK: simulation.spawn @unit_0.fork.10.0.0.fork.{{[0-9.]+}}(
// CHECK-NEXT: simulation.suspend.event
// CHECK: simulation.control.leave
// CHECK-LABEL: simulation.func private @unit_0.fork.10.1.1(
// CHECK: simulation.control.disable 1

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 18, 10, "">, source_end_column = 10 : i64, source_end_line = 18 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 18, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 22, 1, "">, source_end_column = 1 : i64, source_end_line = 22 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 22, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"test.sv", 2, 8, "test.sv", 2, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 2 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 2, 8, "test.sv", 2, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 18, 10, "">, source_end_column = 10 : i64, source_end_line = 18 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 2, 1, "test.sv", 18, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"test.sv", 3, 7, "test.sv", 3, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 3 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 3, 7, "test.sv", 3, 10, "">}> {
        }
        talos.sv.symbol.statement_block @s6.blk <{block_kind = 0 : i32, hierarchical_name = "top.blk", name = "blk", node_id = 6 : i64, original_source_range = !talos.source_range<"test.sv", 7, 9, "test.sv", 10, 12, "">, source_end_column = 12 : i64, source_end_line = 10 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 7, 9, "test.sv", 10, 12, "">}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, original_source_range = !talos.source_range<"test.sv", 4, 3, "test.sv", 16, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 16 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 3, "test.sv", 16, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64, original_source_range = !talos.source_range<"test.sv", 4, 11, "test.sv", 16, 6, "">, source_end_column = 6 : i64, source_end_line = 16 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 11, "test.sv", 16, 6, "">}> {
            talos.sv.statement.list <{node_id = 9 : i64, original_source_range = !talos.source_range<"test.sv", 4, 11, "test.sv", 16, 6, "">, source_end_column = 6 : i64, source_end_line = 16 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 11, "test.sv", 16, 6, "">}> {
              talos.sv.statement.block <{block_kind = 1 : i32, node_id = 10 : i64, original_source_range = !talos.source_range<"test.sv", 5, 5, "test.sv", 14, 9, "">, source_end_column = 9 : i64, source_end_line = 14 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 5, "test.sv", 14, 9, "">}> {
                talos.sv.statement.list <{node_id = 11 : i64, original_source_range = !talos.source_range<"test.sv", 5, 5, "test.sv", 14, 9, "">, source_end_column = 9 : i64, source_end_line = 14 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 5, "test.sv", 14, 9, "">}> {
                  talos.sv.statement.block <{node_id = 12 : i64, original_source_range = !talos.source_range<"test.sv", 6, 7, "test.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 6, 7, "test.sv", 12, 10, "">}> {
                    talos.sv.statement.list <{node_id = 13 : i64, original_source_range = !talos.source_range<"test.sv", 6, 7, "test.sv", 12, 10, "">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 6, 7, "test.sv", 12, 10, "">}> {
                      talos.sv.statement.block <{block_path = "top.blk", block_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk, node_id = 14 : i64, original_source_range = !talos.source_range<"test.sv", 8, 11, "test.sv", 9, 44, "">, source_end_column = 44 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 11, "test.sv", 9, 44, "">}> attributes {simulation.vpi_assertion_label = false} {
                        talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, is_procedural = true, node_id = 15 : i64, original_source_range = !talos.source_range<"test.sv", 8, 11, "test.sv", 9, 44, "">, source_end_column = 44 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 11, "test.sv", 9, 44, "">}> attributes {simulation.vpi_assertion_clock = 17 : i64, simulation.vpi_assertion_clock_origin = false} {
                          talos.sv.assertion.clocking <{node_id = 16 : i64, original_source_range = !talos.source_range<"test.sv", 8, 19, "test.sv", 8, 38, "">, source_end_column = 38 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 19, "test.sv", 8, 38, "">}> {
                            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 17 : i64, original_source_range = !talos.source_range<"test.sv", 8, 21, "test.sv", 8, 32, "">, source_end_column = 32 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 21, "test.sv", 8, 32, "">}> {
                              talos.sv.expression.named_value <{node_id = 18 : i64, original_source_range = !talos.source_range<"test.sv", 8, 29, "test.sv", 8, 32, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 29, "test.sv", 8, 32, "">}> attributes {is_signed = false} {
                              }
                            }
                            talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, original_source_range = !talos.source_range<"test.sv", 8, 34, "test.sv", 8, 38, "">, repetition_is_unbounded = false, source_end_column = 38 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 34, "test.sv", 8, 38, "">}> {
                              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 20 : i64, original_source_range = !talos.source_range<"test.sv", 8, 34, "test.sv", 8, 38, "">, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 38 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 34, "test.sv", 8, 38, "">}> attributes {is_signed = false} {
                              }
                            }
                          }
                          talos.sv.statement.expression_statement <{node_id = 21 : i64, original_source_range = !talos.source_range<"test.sv", 8, 40, "test.sv", 8, 68, "">, source_end_column = 68 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 40, "test.sv", 8, 68, "">}> {
                            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 22 : i64, original_source_range = !talos.source_range<"test.sv", 8, 40, "test.sv", 8, 67, "">, semantic_type = !talos.void, source_end_column = 67 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 40, "test.sv", 8, 67, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.blk", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk}> attributes {is_signed = false} {
                              talos.sv.expression.string_literal <{constant_value = "pass %0d", node_id = 23 : i64, original_source_range = !talos.source_range<"test.sv", 8, 49, "test.sv", 8, 59, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 59 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 49, "test.sv", 8, 59, "">}> attributes {is_signed = false} {
                              }
                              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, original_source_range = !talos.source_range<"test.sv", 8, 61, "test.sv", 8, 66, "">, semantic_type = !talos.time, source_end_column = 66 : i64, source_end_line = 8 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 8, 61, "test.sv", 8, 66, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.blk", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk}> attributes {is_signed = false} {
                              }
                            }
                          }
                          talos.sv.statement.expression_statement <{node_id = 25 : i64, original_source_range = !talos.source_range<"test.sv", 9, 16, "test.sv", 9, 44, "">, source_end_column = 44 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 9, 16, "test.sv", 9, 44, "">}> {
                            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 26 : i64, original_source_range = !talos.source_range<"test.sv", 9, 16, "test.sv", 9, 43, "">, semantic_type = !talos.void, source_end_column = 43 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 9, 16, "test.sv", 9, 43, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.blk", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk}> attributes {is_signed = false} {
                              talos.sv.expression.string_literal <{constant_value = "fail %0d", node_id = 27 : i64, original_source_range = !talos.source_range<"test.sv", 9, 25, "test.sv", 9, 35, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 35 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 9, 25, "test.sv", 9, 35, "">}> attributes {is_signed = false} {
                              }
                              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, original_source_range = !talos.source_range<"test.sv", 9, 37, "test.sv", 9, 42, "">, semantic_type = !talos.time, source_end_column = 42 : i64, source_end_line = 9 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 9, 37, "test.sv", 9, 42, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.blk", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk}> attributes {is_signed = false} {
                              }
                            }
                          }
                        }
                      }
                      talos.sv.statement.expression_statement <{node_id = 29 : i64, original_source_range = !talos.source_range<"test.sv", 11, 9, "test.sv", 11, 36, "">, source_end_column = 36 : i64, source_end_line = 11 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 11, 9, "test.sv", 11, 36, "">}> {
                        talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, original_source_range = !talos.source_range<"test.sv", 11, 9, "test.sv", 11, 35, "">, semantic_type = !talos.void, source_end_column = 35 : i64, source_end_line = 11 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 11, 9, "test.sv", 11, 35, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                          talos.sv.expression.string_literal <{constant_value = "out %0d", node_id = 31 : i64, original_source_range = !talos.source_range<"test.sv", 11, 18, "test.sv", 11, 27, "">, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 27 : i64, source_end_line = 11 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 11, 18, "test.sv", 11, 27, "">}> attributes {is_signed = false} {
                          }
                          talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 32 : i64, original_source_range = !talos.source_range<"test.sv", 11, 29, "test.sv", 11, 34, "">, semantic_type = !talos.time, source_end_column = 34 : i64, source_end_line = 11 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 11, 29, "test.sv", 11, 34, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                          }
                        }
                      }
                    }
                  }
                  talos.sv.statement.timed <{node_id = 33 : i64, original_source_range = !talos.source_range<"test.sv", 13, 7, "test.sv", 13, 22, "">, source_end_column = 22 : i64, source_end_line = 13 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 13, 7, "test.sv", 13, 22, "">}> {
                    talos.sv.timing.delay <{node_id = 34 : i64, original_source_range = !talos.source_range<"test.sv", 13, 7, "test.sv", 13, 9, "">, source_end_column = 9 : i64, source_end_line = 13 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 13, 7, "test.sv", 13, 9, "">}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 35 : i64, original_source_range = !talos.source_range<"test.sv", 13, 8, "test.sv", 13, 9, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 9 : i64, source_end_line = 13 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 13, 8, "test.sv", 13, 9, "">}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.statement.disable <{node_id = 36 : i64, original_source_range = !talos.source_range<"test.sv", 13, 10, "test.sv", 13, 22, "">, source_end_column = 22 : i64, source_end_line = 13 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 13, 10, "test.sv", 13, 22, "">, target_path = "top.blk", target_symbol = @s1.$root::@s3.top::@s4.top::@s6.blk}> {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 37 : i64, original_source_range = !talos.source_range<"test.sv", 15, 5, "test.sv", 15, 35, "">, source_end_column = 35 : i64, source_end_line = 15 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 15, 5, "test.sv", 15, 35, "">}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 38 : i64, original_source_range = !talos.source_range<"test.sv", 15, 5, "test.sv", 15, 34, "">, semantic_type = !talos.void, source_end_column = 34 : i64, source_end_line = 15 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 15, 5, "test.sv", 15, 34, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "joined %0d", node_id = 39 : i64, original_source_range = !talos.source_range<"test.sv", 15, 14, "test.sv", 15, 26, "">, semantic_type = !talos.ranged_packed_array<79 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 26 : i64, source_end_line = 15 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 15, 14, "test.sv", 15, 26, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 40 : i64, original_source_range = !talos.source_range<"test.sv", 15, 28, "test.sv", 15, 33, "">, semantic_type = !talos.time, source_end_column = 33 : i64, source_end_line = 15 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 15, 28, "test.sv", 15, 33, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 41 : i64, original_source_range = !talos.source_range<"test.sv", 17, 3, "test.sv", 17, 61, "">, procedure_kind = 0 : i32, source_end_column = 61 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 3, "test.sv", 17, 61, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 42 : i64, original_source_range = !talos.source_range<"test.sv", 17, 11, "test.sv", 17, 61, "">, source_end_column = 61 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 11, "test.sv", 17, 61, "">}> {
            talos.sv.statement.list <{node_id = 43 : i64, original_source_range = !talos.source_range<"test.sv", 17, 11, "test.sv", 17, 61, "">, source_end_column = 61 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 11, "test.sv", 17, 61, "">}> {
              talos.sv.statement.timed <{node_id = 44 : i64, original_source_range = !talos.source_range<"test.sv", 17, 17, "test.sv", 17, 26, "">, source_end_column = 26 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 17, "test.sv", 17, 26, "">}> {
                talos.sv.timing.delay <{node_id = 45 : i64, original_source_range = !talos.source_range<"test.sv", 17, 17, "test.sv", 17, 19, "">, source_end_column = 19 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 17, "test.sv", 17, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 46 : i64, original_source_range = !talos.source_range<"test.sv", 17, 18, "test.sv", 17, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 18, "test.sv", 17, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 47 : i64, original_source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 26, "">, source_end_column = 26 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 26, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 48 : i64, original_source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 25, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 49 : i64, original_source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 23, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 20, "test.sv", 17, 23, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 50 : i64, original_source_range = !talos.source_range<"test.sv", 17, 24, "test.sv", 17, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 24, "test.sv", 17, 25, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, original_source_range = !talos.source_range<"test.sv", 17, 24, "test.sv", 17, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 24, "test.sv", 17, 25, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 52 : i64, original_source_range = !talos.source_range<"test.sv", 17, 27, "test.sv", 17, 57, "">, source_end_column = 57 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 27, "test.sv", 17, 57, "">}> {
                talos.sv.timing.delay <{node_id = 53 : i64, original_source_range = !talos.source_range<"test.sv", 17, 27, "test.sv", 17, 29, "">, source_end_column = 29 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 27, "test.sv", 17, 29, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 54 : i64, original_source_range = !talos.source_range<"test.sv", 17, 28, "test.sv", 17, 29, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 29 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 28, "test.sv", 17, 29, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 55 : i64, original_source_range = !talos.source_range<"test.sv", 17, 30, "test.sv", 17, 57, "">, source_end_column = 57 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 30, "test.sv", 17, 57, "">}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 56 : i64, original_source_range = !talos.source_range<"test.sv", 17, 30, "test.sv", 17, 56, "">, semantic_type = !talos.void, source_end_column = 56 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 30, "test.sv", 17, 56, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "end %0d", node_id = 57 : i64, original_source_range = !talos.source_range<"test.sv", 17, 39, "test.sv", 17, 48, "">, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 48 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 39, "test.sv", 17, 48, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 58 : i64, original_source_range = !talos.source_range<"test.sv", 17, 50, "test.sv", 17, 55, "">, semantic_type = !talos.time, source_end_column = 55 : i64, source_end_line = 17 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 17, 50, "test.sv", 17, 55, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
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

