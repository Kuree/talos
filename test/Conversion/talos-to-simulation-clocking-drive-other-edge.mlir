// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A drive executed at the event of a clocking block on edge clk is not known
// to execute at the event of a clocking block on negedge clk: that edge may
// be a posedge. It acts as if it executed at the next event of its own
// clocking block (IEEE 1800-2023 14.16) unless that event occurred in this
// time step, which the drive asks the runtime:
//
//   module top;
//     bit clk, q;
//     clocking any_edge @(edge clk); endclocking
//     clocking falling @(negedge clk); output q; endclocking
//     program p;
//       initial begin
//         @(any_edge); falling.q <= 1;
//         #1 $display("before %b",q);
//         #3 $display("after %b",q);
//       end
//     endprogram
//     initial begin #2 clk=1; #3 clk=0; end
//   endmodule

// CHECK: simulation.clocking_output.track negedge %{{.*}} width 1

// CHECK-LABEL: simulation.func private @unit_1.$clocking_output.{{[0-9]+}}(
// CHECK: %[[NOW:.*]] = simulation.clocking_output.current negedge %arg2
// CHECK-NEXT: cf.cond_br %[[NOW]], ^[[DRIVE:bb[0-9]+]], ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.edge negedge %arg2 to ^[[DRIVE]]
// CHECK: ^[[DRIVE]]:
// CHECK: simulation.nba.enqueue

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.p <{definition_kind = 2 : i32, hierarchical_name = "top.p", name = "p", node_id = 0 : i64, original_source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">, source_end_column = 13 : i64, source_end_line = 11 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 13, 10, "">, source_end_column = 10 : i64, source_end_line = 13 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 13, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 16, 1, "">, source_end_column = 1 : i64, source_end_line = 16 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 16, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r24.sv", 1, 8, "r24.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 1, 8, "r24.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 13, 10, "">, source_end_column = 10 : i64, source_end_line = 13 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 1, 1, "r24.sv", 13, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"r24.sv", 2, 7, "r24.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 2, 7, "r24.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s7.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, original_source_range = !talos.source_range<"r24.sv", 2, 12, "r24.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 2, 12, "r24.sv", 2, 13, "">}> {
        }
        talos.sv.symbol.clocking_block @s8.any_edge <{hierarchical_name = "top.any_edge", is_default = false, is_global = false, name = "any_edge", node_id = 8 : i64, original_source_range = !talos.source_range<"r24.sv", 3, 3, "r24.sv", 3, 45, "">, source_end_column = 45 : i64, source_end_line = 3 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 3, 3, "r24.sv", 3, 45, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 3 : i32, has_iff = false, node_id = 9 : i64, original_source_range = !talos.source_range<"r24.sv", 3, 23, "r24.sv", 3, 31, "">, source_end_column = 31 : i64, source_end_line = 3 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 3, 23, "r24.sv", 3, 31, "">}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, original_source_range = !talos.source_range<"r24.sv", 3, 28, "r24.sv", 3, 31, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 3 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 3, 28, "r24.sv", 3, 31, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.clocking_block @s9.falling <{hierarchical_name = "top.falling", is_default = false, is_global = false, name = "falling", node_id = 11 : i64, original_source_range = !talos.source_range<"r24.sv", 4, 3, "r24.sv", 4, 57, "">, source_end_column = 57 : i64, source_end_line = 4 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 4, 3, "r24.sv", 4, 57, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 12 : i64, original_source_range = !talos.source_range<"r24.sv", 4, 22, "r24.sv", 4, 33, "">, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 4, 22, "r24.sv", 4, 33, "">}> {
            talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"r24.sv", 4, 30, "r24.sv", 4, 33, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 4, 30, "r24.sv", 4, 33, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s10.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.falling.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 14 : i64, original_source_range = !talos.source_range<"r24.sv", 4, 43, "r24.sv", 4, 44, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 44 : i64, source_end_line = 4 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 4, 43, "r24.sv", 4, 44, "">}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, original_source_range = !talos.source_range<"r24.sv", 4, 43, "r24.sv", 4, 44, "">, referenced_path = "top.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 44 : i64, source_end_line = 4 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 4, 43, "r24.sv", 4, 44, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 16 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 3, "r24.sv", 12, 40, "">, procedure_kind = 0 : i32, source_end_column = 40 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 3, "r24.sv", 12, 40, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 17 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 11, "r24.sv", 12, 40, "">, source_end_column = 40 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 11, "r24.sv", 12, 40, "">}> {
            talos.sv.statement.list <{node_id = 18 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 11, "r24.sv", 12, 40, "">, source_end_column = 40 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 11, "r24.sv", 12, 40, "">}> {
              talos.sv.statement.timed <{node_id = 19 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 17, "r24.sv", 12, 26, "">, source_end_column = 26 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 17, "r24.sv", 12, 26, "">}> {
                talos.sv.timing.delay <{node_id = 20 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 17, "r24.sv", 12, 19, "">, source_end_column = 19 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 17, "r24.sv", 12, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 21 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 18, "r24.sv", 12, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 18, "r24.sv", 12, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 22 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 26, "">, source_end_column = 26 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 26, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 25, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 24 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 23, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 20, "r24.sv", 12, 23, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 25 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 24, "r24.sv", 12, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 24, "r24.sv", 12, 25, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 26 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 24, "r24.sv", 12, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 24, "r24.sv", 12, 25, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 27 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 27, "r24.sv", 12, 36, "">, source_end_column = 36 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 27, "r24.sv", 12, 36, "">}> {
                talos.sv.timing.delay <{node_id = 28 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 27, "r24.sv", 12, 29, "">, source_end_column = 29 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 27, "r24.sv", 12, 29, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 29 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 28, "r24.sv", 12, 29, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 29 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 28, "r24.sv", 12, 29, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 30 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 36, "">, source_end_column = 36 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 36, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 35, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 32 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 33, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 30, "r24.sv", 12, 33, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 33 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 34, "r24.sv", 12, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 34, "r24.sv", 12, 35, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 34 : i64, original_source_range = !talos.source_range<"r24.sv", 12, 34, "r24.sv", 12, 35, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 35 : i64, source_end_line = 12 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 12, 34, "r24.sv", 12, 35, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s12.p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 35 : i64, original_source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">, referenced_path = "top.p", referenced_symbol = @s0.p, source_end_column = 13 : i64, source_end_line = 11 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">}> {
          talos.sv.symbol.instance_body @s13.p <{hierarchical_name = "top.p", name = "p", node_id = 36 : i64, original_source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">, source_end_column = 13 : i64, source_end_line = 11 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 5, 3, "r24.sv", 11, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "p", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 602 : i32} {
            talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top.p", node_id = 37 : i64, original_source_range = !talos.source_range<"r24.sv", 6, 5, "r24.sv", 10, 8, "">, procedure_kind = 0 : i32, source_end_column = 8 : i64, source_end_line = 10 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 6, 5, "r24.sv", 10, 8, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.block <{node_id = 38 : i64, original_source_range = !talos.source_range<"r24.sv", 6, 13, "r24.sv", 10, 8, "">, source_end_column = 8 : i64, source_end_line = 10 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 6, 13, "r24.sv", 10, 8, "">}> {
                talos.sv.statement.list <{node_id = 39 : i64, original_source_range = !talos.source_range<"r24.sv", 6, 13, "r24.sv", 10, 8, "">, source_end_column = 8 : i64, source_end_line = 10 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 6, 13, "r24.sv", 10, 8, "">}> {
                  talos.sv.statement.timed <{node_id = 40 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 7, "r24.sv", 7, 19, "">, source_end_column = 19 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 7, "r24.sv", 7, 19, "">}> {
                    talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 41 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 9, "r24.sv", 7, 17, "">, source_end_column = 17 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 9, "r24.sv", 7, 17, "">}> {
                      talos.sv.expression.arbitrary_symbol <{node_id = 42 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 9, "r24.sv", 7, 17, "">, referenced_path = "top.any_edge", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.any_edge, semantic_type = !talos.void, source_end_column = 17 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 9, "r24.sv", 7, 17, "">}> attributes {clocking_block_event, clocking_event_edge = 3 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, is_signed = false} {
                      }
                    }
                    talos.sv.statement.empty <{node_id = 43 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 18, "r24.sv", 7, 19, "">, source_end_column = 19 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 18, "r24.sv", 7, 19, "">}> {
                    }
                  }
                  talos.sv.statement.expression_statement <{node_id = 44 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 35, "">, source_end_column = 35 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 35, "">}> {
                    talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 45 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 34, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 34 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 34, "">}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 46 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 29, "">, referenced_path = "top.falling.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.falling::@s10.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 29 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 20, "r24.sv", 7, 29, "">}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 2 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s2.$root::@s4.top::@s5.top::@s7.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                      }
                      talos.sv.expression.conversion <{node_id = 47 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 33, "r24.sv", 7, 34, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 34 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 33, "r24.sv", 7, 34, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 48 : i64, original_source_range = !talos.source_range<"r24.sv", 7, 33, "r24.sv", 7, 34, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 34 : i64, source_end_line = 7 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 7, 33, "r24.sv", 7, 34, "">}> attributes {is_signed = true} {
                        }
                      }
                    }
                  }
                  talos.sv.statement.timed <{node_id = 49 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 7, "r24.sv", 8, 34, "">, source_end_column = 34 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 7, "r24.sv", 8, 34, "">}> {
                    talos.sv.timing.delay <{node_id = 50 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 7, "r24.sv", 8, 9, "">, source_end_column = 9 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 7, "r24.sv", 8, 9, "">}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 51 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 8, "r24.sv", 8, 9, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 9 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 8, "r24.sv", 8, 9, "">}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 52 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 10, "r24.sv", 8, 34, "">, source_end_column = 34 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 10, "r24.sv", 8, 34, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 53 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 10, "r24.sv", 8, 33, "">, semantic_type = !talos.void, source_end_column = 33 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 10, "r24.sv", 8, 33, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s12.p::@s13.p}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "before %b", node_id = 54 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 19, "r24.sv", 8, 30, "">, semantic_type = !talos.ranged_packed_array<71 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 30 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 19, "r24.sv", 8, 30, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.named_value <{node_id = 55 : i64, original_source_range = !talos.source_range<"r24.sv", 8, 31, "r24.sv", 8, 32, "">, referenced_path = "top.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 8 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 8, 31, "r24.sv", 8, 32, "">}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                  talos.sv.statement.timed <{node_id = 56 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 7, "r24.sv", 9, 33, "">, source_end_column = 33 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 7, "r24.sv", 9, 33, "">}> {
                    talos.sv.timing.delay <{node_id = 57 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 7, "r24.sv", 9, 9, "">, source_end_column = 9 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 7, "r24.sv", 9, 9, "">}> {
                      talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 58 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 8, "r24.sv", 9, 9, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 9 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 8, "r24.sv", 9, 9, "">}> attributes {is_signed = true} {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 59 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 10, "r24.sv", 9, 33, "">, source_end_column = 33 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 10, "r24.sv", 9, 33, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 60 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 10, "r24.sv", 9, 32, "">, semantic_type = !talos.void, source_end_column = 32 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 10, "r24.sv", 9, 32, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s12.p::@s13.p}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "after %b", node_id = 61 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 19, "r24.sv", 9, 29, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 29 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 19, "r24.sv", 9, 29, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.named_value <{node_id = 62 : i64, original_source_range = !talos.source_range<"r24.sv", 9, 30, "r24.sv", 9, 31, "">, referenced_path = "top.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.q, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 9 : i64, source_file = "r24.sv", source_range = !talos.source_range<"r24.sv", 9, 30, "r24.sv", 9, 31, "">}> attributes {is_signed = false} {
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

