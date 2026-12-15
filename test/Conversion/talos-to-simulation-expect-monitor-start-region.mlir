// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The first evaluation of an expect is on the next clocking event after the
// statement executes (IEEE 1800-2023 16.17), even one that a nonblocking
// assignment made before it makes later in the same time step. The monitor
// starts in the region of the thread that executes expect (active, 2) and
// waits for its clock there; its waits resume in the Observed region (8).
//
//   module top;
//     bit clk;
//     initial begin
//       #2 clk <= 1;
//       expect (@(posedge clk) 1'b1) $display("pass %0d", $time);
//       else $display("fail %0d", $time);
//     end
//     initial begin #3 clk=0; #3 clk=1; end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.fork.{{[0-9.]+}}(
// CHECK-SAME: home_region = 2 : i32
// CHECK: simulation.spawn @unit_0.fork.{{[0-9.]+}}.$expect_eos
// CHECK-NEXT: simulation.suspend.edge posedge %arg1 to ^{{bb[0-9]+}}({{.*}}) <{resume_region = 8 : i32

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 9, 10, "">, source_end_column = 10 : i64, source_end_line = 9 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 9, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 11, 1, "">, source_end_column = 1 : i64, source_end_line = 11 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 11, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"r23.sv", 1, 8, "r23.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 1, 8, "r23.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 9, 10, "">, source_end_column = 10 : i64, source_end_line = 9 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 1, 1, "r23.sv", 9, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"r23.sv", 2, 7, "r23.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 2, 7, "r23.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, original_source_range = !talos.source_range<"r23.sv", 3, 3, "r23.sv", 7, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 7 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 3, 3, "r23.sv", 7, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64, original_source_range = !talos.source_range<"r23.sv", 3, 11, "r23.sv", 7, 6, "">, source_end_column = 6 : i64, source_end_line = 7 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 3, 11, "r23.sv", 7, 6, "">}> {
            talos.sv.statement.list <{node_id = 8 : i64, original_source_range = !talos.source_range<"r23.sv", 3, 11, "r23.sv", 7, 6, "">, source_end_column = 6 : i64, source_end_line = 7 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 3, 11, "r23.sv", 7, 6, "">}> {
              talos.sv.statement.timed <{node_id = 9 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 5, "r23.sv", 4, 17, "">, source_end_column = 17 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 5, "r23.sv", 4, 17, "">}> {
                talos.sv.timing.delay <{node_id = 10 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 5, "r23.sv", 4, 7, "">, source_end_column = 7 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 5, "r23.sv", 4, 7, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 11 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 6, "r23.sv", 4, 7, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 7 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 6, "r23.sv", 4, 7, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 12 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 17, "">, source_end_column = 17 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 17, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 13 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 16, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 11, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 11 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 8, "r23.sv", 4, 11, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 15 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 15, "r23.sv", 4, 16, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 16 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 15, "r23.sv", 4, 16, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 16 : i64, original_source_range = !talos.source_range<"r23.sv", 4, 15, "r23.sv", 4, 16, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 16 : i64, source_end_line = 4 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 4, 15, "r23.sv", 4, 16, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, is_procedural = true, node_id = 17 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 5, "r23.sv", 6, 38, "">, source_end_column = 38 : i64, source_end_line = 6 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 5, "r23.sv", 6, 38, "">}> attributes {simulation.vpi_assertion_clock = 19 : i64, simulation.vpi_assertion_clock_origin = false} {
                talos.sv.assertion.clocking <{node_id = 18 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 13, "r23.sv", 5, 32, "">, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 13, "r23.sv", 5, 32, "">}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 19 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 15, "r23.sv", 5, 26, "">, source_end_column = 26 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 15, "r23.sv", 5, 26, "">}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 23, "r23.sv", 5, 26, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 23, "r23.sv", 5, 26, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 21 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 28, "r23.sv", 5, 32, "">, repetition_is_unbounded = false, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 28, "r23.sv", 5, 32, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 22 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 28, "r23.sv", 5, 32, "">, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 28, "r23.sv", 5, 32, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 23 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 34, "r23.sv", 5, 62, "">, source_end_column = 62 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 34, "r23.sv", 5, 62, "">}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 34, "r23.sv", 5, 61, "">, semantic_type = !talos.void, source_end_column = 61 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 34, "r23.sv", 5, 61, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "pass %0d", node_id = 25 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 43, "r23.sv", 5, 53, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 53 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 43, "r23.sv", 5, 53, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 26 : i64, original_source_range = !talos.source_range<"r23.sv", 5, 55, "r23.sv", 5, 60, "">, semantic_type = !talos.time, source_end_column = 60 : i64, source_end_line = 5 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 5, 55, "r23.sv", 5, 60, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 27 : i64, original_source_range = !talos.source_range<"r23.sv", 6, 10, "r23.sv", 6, 38, "">, source_end_column = 38 : i64, source_end_line = 6 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 6, 10, "r23.sv", 6, 38, "">}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 28 : i64, original_source_range = !talos.source_range<"r23.sv", 6, 10, "r23.sv", 6, 37, "">, semantic_type = !talos.void, source_end_column = 37 : i64, source_end_line = 6 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 6, 10, "r23.sv", 6, 37, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "fail %0d", node_id = 29 : i64, original_source_range = !talos.source_range<"r23.sv", 6, 19, "r23.sv", 6, 29, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 29 : i64, source_end_line = 6 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 6, 19, "r23.sv", 6, 29, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 30 : i64, original_source_range = !talos.source_range<"r23.sv", 6, 31, "r23.sv", 6, 36, "">, semantic_type = !talos.time, source_end_column = 36 : i64, source_end_line = 6 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 6, 31, "r23.sv", 6, 36, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 31 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 3, "r23.sv", 8, 40, "">, procedure_kind = 0 : i32, source_end_column = 40 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 3, "r23.sv", 8, 40, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 32 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 11, "r23.sv", 8, 40, "">, source_end_column = 40 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 11, "r23.sv", 8, 40, "">}> {
            talos.sv.statement.list <{node_id = 33 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 11, "r23.sv", 8, 40, "">, source_end_column = 40 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 11, "r23.sv", 8, 40, "">}> {
              talos.sv.statement.timed <{node_id = 34 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 17, "r23.sv", 8, 26, "">, source_end_column = 26 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 17, "r23.sv", 8, 26, "">}> {
                talos.sv.timing.delay <{node_id = 35 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 17, "r23.sv", 8, 19, "">, source_end_column = 19 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 17, "r23.sv", 8, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 36 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 18, "r23.sv", 8, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 18, "r23.sv", 8, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 37 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 26, "">, source_end_column = 26 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 26, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 38 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 25, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 39 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 23, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 20, "r23.sv", 8, 23, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 40 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 24, "r23.sv", 8, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 24, "r23.sv", 8, 25, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 41 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 24, "r23.sv", 8, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 24, "r23.sv", 8, 25, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 42 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 27, "r23.sv", 8, 36, "">, source_end_column = 36 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 27, "r23.sv", 8, 36, "">}> {
                talos.sv.timing.delay <{node_id = 43 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 27, "r23.sv", 8, 29, "">, source_end_column = 29 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 27, "r23.sv", 8, 29, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 44 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 28, "r23.sv", 8, 29, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 29 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 28, "r23.sv", 8, 29, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 45 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 36, "">, source_end_column = 36 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 36, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 46 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 35, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 47 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 33, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 30, "r23.sv", 8, 33, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 48 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 34, "r23.sv", 8, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 34, "r23.sv", 8, 35, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 49 : i64, original_source_range = !talos.source_range<"r23.sv", 8, 34, "r23.sv", 8, 35, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 35 : i64, source_end_line = 8 : i64, source_file = "r23.sv", source_range = !talos.source_range<"r23.sv", 8, 34, "r23.sv", 8, 35, "">}> attributes {is_signed = true} {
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

