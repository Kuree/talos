// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A clock tick whose attempt `disable iff` cancels is still a tick of the
// assertion clock: $stable at the next tick compares with the value sampled
// at it (IEEE 1800-2023 16.5.1, 16.9.3). The disabled path advances the same
// sampled value history as the enabled one.
//
//   module top;
//     bit clk, d;
//     int yes, no;
//     clocking cb @(edge clk); endclocking
//     assert property (@(cb) disable iff (clk) $stable(d)) yes++; else no++;
//     initial begin #1 d=1; #1 clk=1; #1 clk=0; #1 $display("%0d %0d",yes,no); end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge both
// CHECK: cf.cond_br %{{.+}}, ^[[DISABLED:bb[0-9]+]](
// CHECK: ^[[DISABLED]](
// CHECK: simulation.ref.store
// CHECK: %[[SAMPLE:.+]] = simulation.assert.sampled_read
// CHECK-NEXT: %[[GATE:.+]] = arith.constant
// CHECK-NEXT: simulation.assert.sampled_history %arg0 from %[[SAMPLE]] gate %[[GATE]] id [[ID:[0-9]+]] depth 1
// CHECK-NEXT: cf.br
// CHECK: simulation.assert.sampled_history {{.*}} id [[ID]] depth 1

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 7, 10, "">, source_end_column = 10 : i64, source_end_line = 7 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 7, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 9, 1, "">, source_end_column = 1 : i64, source_end_line = 9 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 9, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"r30.sv", 1, 8, "r30.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 1, 8, "r30.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 7, 10, "">, source_end_column = 10 : i64, source_end_line = 7 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 1, 1, "r30.sv", 7, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, original_source_range = !talos.source_range<"r30.sv", 2, 7, "r30.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 2, 7, "r30.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s6.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 6 : i64, original_source_range = !talos.source_range<"r30.sv", 2, 12, "r30.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 2, 12, "r30.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.variable @s7.yes <{hierarchical_name = "top.yes", lifetime = 1 : i32, name = "yes", node_id = 7 : i64, original_source_range = !talos.source_range<"r30.sv", 3, 7, "r30.sv", 3, 10, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 10 : i64, source_end_line = 3 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 3, 7, "r30.sv", 3, 10, "">}> {
        }
        talos.sv.symbol.variable @s8.no <{hierarchical_name = "top.no", lifetime = 1 : i32, name = "no", node_id = 8 : i64, original_source_range = !talos.source_range<"r30.sv", 3, 12, "r30.sv", 3, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 3, 12, "r30.sv", 3, 14, "">}> {
        }
        talos.sv.symbol.clocking_block @s9.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 9 : i64, original_source_range = !talos.source_range<"r30.sv", 4, 3, "r30.sv", 4, 39, "">, source_end_column = 39 : i64, source_end_line = 4 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 4, 3, "r30.sv", 4, 39, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 3 : i32, has_iff = false, node_id = 10 : i64, original_source_range = !talos.source_range<"r30.sv", 4, 17, "r30.sv", 4, 25, "">, source_end_column = 25 : i64, source_end_line = 4 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 4, 17, "r30.sv", 4, 25, "">}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, original_source_range = !talos.source_range<"r30.sv", 4, 22, "r30.sv", 4, 25, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 4 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 4, 22, "r30.sv", 4, 25, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 12 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 3, "r30.sv", 5, 73, "">, procedure_kind = 2 : i32, source_end_column = 73 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 3, "r30.sv", 5, 73, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 13 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 3, "r30.sv", 5, 73, "">, source_end_column = 73 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 3, "r30.sv", 5, 73, "">}> attributes {simulation.vpi_assertion_clock = 15 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 14 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 20, "r30.sv", 5, 54, "">, source_end_column = 54 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 20, "r30.sv", 5, 54, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 15 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 22, "r30.sv", 5, 24, "">, source_end_column = 24 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 22, "r30.sv", 5, 24, "">}> {
                talos.sv.expression.arbitrary_symbol <{node_id = 16 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 22, "r30.sv", 5, 24, "">, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb, semantic_type = !talos.void, source_end_column = 24 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 22, "r30.sv", 5, 24, "">}> attributes {clocking_block_event, clocking_event_edge = 3 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, is_signed = false} {
                }
              }
              talos.sv.assertion.disable_iff <{node_id = 17 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 26, "r30.sv", 5, 43, "">, source_end_column = 43 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 26, "r30.sv", 5, 43, "">}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 39, "r30.sv", 5, 42, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 42 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 39, "r30.sv", 5, 42, "">}> attributes {is_signed = false} {
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 44, "r30.sv", 5, 54, "">, repetition_is_unbounded = false, source_end_column = 54 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 44, "r30.sv", 5, 54, "">}> {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$stable", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 44, "r30.sv", 5, 54, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 54 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 44, "r30.sv", 5, 54, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 21 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 52, "r30.sv", 5, 53, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 53 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 52, "r30.sv", 5, 53, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 22 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 62, "">, source_end_column = 62 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 62, "">}> {
              talos.sv.expression.unary_op <{node_id = 23 : i64, operator_kind = 12 : i32, original_source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 61, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 61 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 61, "">}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 24 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 59, "">, referenced_path = "top.yes", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.yes, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 59 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 56, "r30.sv", 5, 59, "">}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 25 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 73, "">, source_end_column = 73 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 73, "">}> {
              talos.sv.expression.unary_op <{node_id = 26 : i64, operator_kind = 12 : i32, original_source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 72, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 72 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 72, "">}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 27 : i64, original_source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 70, "">, referenced_path = "top.no", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.no, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 70 : i64, source_end_line = 5 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 5, 68, "r30.sv", 5, 70, "">}> attributes {is_signed = true} {
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 28 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 3, "r30.sv", 6, 79, "">, procedure_kind = 0 : i32, source_end_column = 79 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 3, "r30.sv", 6, 79, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 29 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 11, "r30.sv", 6, 79, "">, source_end_column = 79 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 11, "r30.sv", 6, 79, "">}> {
            talos.sv.statement.list <{node_id = 30 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 11, "r30.sv", 6, 79, "">, source_end_column = 79 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 11, "r30.sv", 6, 79, "">}> {
              talos.sv.statement.timed <{node_id = 31 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 17, "r30.sv", 6, 24, "">, source_end_column = 24 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 17, "r30.sv", 6, 24, "">}> {
                talos.sv.timing.delay <{node_id = 32 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 17, "r30.sv", 6, 19, "">, source_end_column = 19 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 17, "r30.sv", 6, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 33 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 18, "r30.sv", 6, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 18, "r30.sv", 6, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 34 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 24, "">, source_end_column = 24 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 24, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 35 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 23, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 36 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 21, "">, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 20, "r30.sv", 6, 21, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 37 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 22, "r30.sv", 6, 23, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 22, "r30.sv", 6, 23, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 38 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 22, "r30.sv", 6, 23, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 23 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 22, "r30.sv", 6, 23, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 39 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 25, "r30.sv", 6, 34, "">, source_end_column = 34 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 25, "r30.sv", 6, 34, "">}> {
                talos.sv.timing.delay <{node_id = 40 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 25, "r30.sv", 6, 27, "">, source_end_column = 27 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 25, "r30.sv", 6, 27, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 41 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 26, "r30.sv", 6, 27, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 27 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 26, "r30.sv", 6, 27, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 42 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 34, "">, source_end_column = 34 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 34, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 33, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 44 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 31, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 28, "r30.sv", 6, 31, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 45 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 32, "r30.sv", 6, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 32, "r30.sv", 6, 33, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 46 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 32, "r30.sv", 6, 33, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 33 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 32, "r30.sv", 6, 33, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 47 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 35, "r30.sv", 6, 44, "">, source_end_column = 44 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 35, "r30.sv", 6, 44, "">}> {
                talos.sv.timing.delay <{node_id = 48 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 35, "r30.sv", 6, 37, "">, source_end_column = 37 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 35, "r30.sv", 6, 37, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 49 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 36, "r30.sv", 6, 37, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 37 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 36, "r30.sv", 6, 37, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 50 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 44, "">, source_end_column = 44 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 44, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 43, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 43 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 43, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 52 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 41, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 41 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 38, "r30.sv", 6, 41, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 53 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 42, "r30.sv", 6, 43, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 43 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 42, "r30.sv", 6, 43, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 54 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 42, "r30.sv", 6, 43, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 43 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 42, "r30.sv", 6, 43, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 55 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 45, "r30.sv", 6, 75, "">, source_end_column = 75 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 45, "r30.sv", 6, 75, "">}> {
                talos.sv.timing.delay <{node_id = 56 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 45, "r30.sv", 6, 47, "">, source_end_column = 47 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 45, "r30.sv", 6, 47, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 57 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 46, "r30.sv", 6, 47, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 47 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 46, "r30.sv", 6, 47, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 58 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 48, "r30.sv", 6, 75, "">, source_end_column = 75 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 48, "r30.sv", 6, 75, "">}> {
                  talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 59 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 48, "r30.sv", 6, 74, "">, semantic_type = !talos.void, source_end_column = 74 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 48, "r30.sv", 6, 74, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%0d %0d", node_id = 60 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 57, "r30.sv", 6, 66, "">, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 66 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 57, "r30.sv", 6, 66, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 61 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 67, "r30.sv", 6, 70, "">, referenced_path = "top.yes", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.yes, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 70 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 67, "r30.sv", 6, 70, "">}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 62 : i64, original_source_range = !talos.source_range<"r30.sv", 6, 71, "r30.sv", 6, 73, "">, referenced_path = "top.no", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.no, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 73 : i64, source_end_line = 6 : i64, source_file = "r30.sv", source_range = !talos.source_range<"r30.sv", 6, 71, "r30.sv", 6, 73, "">}> attributes {is_signed = true} {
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

