// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.10, 14.11: the monitor of a clocking event with iff
// triggers the clocking block event in the Observed region. After #0 the
// program asks whether that event has been triggered in this time step: a
// ##0 then continues at once, and otherwise waits for it.
//
//   module top;
//     bit clk, en = 1;
//     clocking cb @(edge clk iff en); endclocking
//     initial begin #2 clk=1; #2 clk=0; end
//     program p;
//       default clocking cb;
//       initial repeat(2) begin
//         @(cb); #0; $display("pre %0d",$time); ##0; $display("post %0d",$time);
//       end
//     endprogram
//   endmodule

// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.delay
// CHECK: simulation.display
// CHECK-NEXT: %[[OCCURRED:.+]] = simulation.event.triggered %arg1
// CHECK-NEXT: cf.cond_br %[[OCCURRED]], ^[[POST:bb[0-9]+]](%{{.+}}), ^[[WAIT:bb[0-9]+]](
// CHECK: ^[[POST]](
// CHECK: simulation.display
// CHECK: ^[[WAIT]](
// CHECK-NEXT: simulation.suspend.event %arg1 to ^[[POST]](

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.p <{definition_kind = 2 : i32, hierarchical_name = "top.p", name = "p", node_id = 0 : i64, original_source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 11, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 16, 1, "">, source_end_column = 1 : i64, source_end_line = 16 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 16, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r17.sv", 1, 8, "r17.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 1, 8, "r17.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 1, 1, "r17.sv", 11, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"r17.sv", 2, 7, "r17.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 2, 7, "r17.sv", 2, 10, "">}> {
        }
        talos.sv.symbol.variable @s7.en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 7 : i64, original_source_range = !talos.source_range<"r17.sv", 2, 12, "r17.sv", 2, 18, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 18 : i64, source_end_line = 2 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 2, 12, "r17.sv", 2, 18, "">}> {
          talos.sv.expression.conversion <{node_id = 8 : i64, original_source_range = !talos.source_range<"r17.sv", 2, 17, "r17.sv", 2, 18, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 18 : i64, source_end_line = 2 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 2, 17, "r17.sv", 2, 18, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 9 : i64, original_source_range = !talos.source_range<"r17.sv", 2, 17, "r17.sv", 2, 18, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 18 : i64, source_end_line = 2 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 2, 17, "r17.sv", 2, 18, "">}> attributes {is_signed = true} {
            }
          }
        }
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 10 : i64, original_source_range = !talos.source_range<"r17.sv", 3, 3, "r17.sv", 3, 46, "">, source_end_column = 46 : i64, source_end_line = 3 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 3, 3, "r17.sv", 3, 46, "">}> attributes {clocking_event_monitor} {
          talos.sv.timing.signal_event <{edge_kind = 3 : i32, has_iff = true, node_id = 11 : i64, original_source_range = !talos.source_range<"r17.sv", 3, 17, "r17.sv", 3, 32, "">, source_end_column = 32 : i64, source_end_line = 3 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 3, 17, "r17.sv", 3, 32, "">}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, original_source_range = !talos.source_range<"r17.sv", 3, 22, "r17.sv", 3, 25, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 3 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 3, 22, "r17.sv", 3, 25, "">}> attributes {is_signed = false} {
            }
            talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"r17.sv", 3, 30, "r17.sv", 3, 32, "">, referenced_path = "top.en", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 3 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 3, 30, "r17.sv", 3, 32, "">}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 14 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 3, "r17.sv", 4, 40, "">, procedure_kind = 0 : i32, source_end_column = 40 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 3, "r17.sv", 4, 40, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 15 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 11, "r17.sv", 4, 40, "">, source_end_column = 40 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 11, "r17.sv", 4, 40, "">}> {
            talos.sv.statement.list <{node_id = 16 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 11, "r17.sv", 4, 40, "">, source_end_column = 40 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 11, "r17.sv", 4, 40, "">}> {
              talos.sv.statement.timed <{node_id = 17 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 17, "r17.sv", 4, 26, "">, source_end_column = 26 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 17, "r17.sv", 4, 26, "">}> {
                talos.sv.timing.delay <{node_id = 18 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 17, "r17.sv", 4, 19, "">, source_end_column = 19 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 17, "r17.sv", 4, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 19 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 18, "r17.sv", 4, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 18, "r17.sv", 4, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 20 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 26, "">, source_end_column = 26 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 26, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 25, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 22 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 23, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 23 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 20, "r17.sv", 4, 23, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 23 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 24, "r17.sv", 4, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 24, "r17.sv", 4, 25, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 24 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 24, "r17.sv", 4, 25, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 25 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 24, "r17.sv", 4, 25, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 25 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 27, "r17.sv", 4, 36, "">, source_end_column = 36 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 27, "r17.sv", 4, 36, "">}> {
                talos.sv.timing.delay <{node_id = 26 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 27, "r17.sv", 4, 29, "">, source_end_column = 29 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 27, "r17.sv", 4, 29, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 27 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 28, "r17.sv", 4, 29, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 29 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 28, "r17.sv", 4, 29, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 28 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 36, "">, source_end_column = 36 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 36, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 29 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 35, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 30 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 33, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 30, "r17.sv", 4, 33, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 31 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 34, "r17.sv", 4, 35, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 34, "r17.sv", 4, 35, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 32 : i64, original_source_range = !talos.source_range<"r17.sv", 4, 34, "r17.sv", 4, 35, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 4, 34, "r17.sv", 4, 35, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance @s10.p <{hierarchical_name = "top.p", is_uninstantiated = false, name = "p", node_id = 33 : i64, original_source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">, referenced_path = "top.p", referenced_symbol = @s0.p, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">}> {
          talos.sv.symbol.instance_body @s11.p <{hierarchical_name = "top.p", name = "p", node_id = 34 : i64, original_source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">, source_end_column = 13 : i64, source_end_line = 10 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 5, 3, "r17.sv", 10, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_default_clocking = @s2.$root::@s4.top::@s5.top::@s8.cb, simulation.vpi_definition_name = "p", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 602 : i32} {
            talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top.p", node_id = 35 : i64, original_source_range = !talos.source_range<"r17.sv", 7, 5, "r17.sv", 9, 8, "">, procedure_kind = 0 : i32, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 7, 5, "r17.sv", 9, 8, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
              talos.sv.statement.repeat_loop <{node_id = 36 : i64, original_source_range = !talos.source_range<"r17.sv", 7, 13, "r17.sv", 9, 8, "">, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 7, 13, "r17.sv", 9, 8, "">}> {
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 37 : i64, original_source_range = !talos.source_range<"r17.sv", 7, 20, "r17.sv", 7, 21, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 21 : i64, source_end_line = 7 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 7, 20, "r17.sv", 7, 21, "">}> attributes {is_signed = true} {
                }
                talos.sv.statement.block <{node_id = 38 : i64, original_source_range = !talos.source_range<"r17.sv", 7, 23, "r17.sv", 9, 8, "">, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 7, 23, "r17.sv", 9, 8, "">}> {
                  talos.sv.statement.list <{node_id = 39 : i64, original_source_range = !talos.source_range<"r17.sv", 7, 23, "r17.sv", 9, 8, "">, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 7, 23, "r17.sv", 9, 8, "">}> {
                    talos.sv.statement.timed <{node_id = 40 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 7, "r17.sv", 8, 13, "">, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 7, "r17.sv", 8, 13, "">}> {
                      talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 41 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 9, "r17.sv", 8, 11, "">, source_end_column = 11 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 9, "r17.sv", 8, 11, "">}> {
                        talos.sv.expression.arbitrary_symbol <{node_id = 42 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 9, "r17.sv", 8, 11, "">, referenced_path = "top.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.cb, semantic_type = !talos.void, source_end_column = 11 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 9, "r17.sv", 8, 11, "">}> attributes {clocking_block_event, clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_raw_edge = 3 : i32, clocking_event_raw_path = "top.clk", clocking_event_raw_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s8.cb, is_signed = false} {
                        }
                      }
                      talos.sv.statement.empty <{node_id = 43 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 12, "r17.sv", 8, 13, "">, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 12, "r17.sv", 8, 13, "">}> {
                      }
                    }
                    talos.sv.statement.timed <{node_id = 44 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 14, "r17.sv", 8, 17, "">, source_end_column = 17 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 14, "r17.sv", 8, 17, "">}> {
                      talos.sv.timing.delay <{node_id = 45 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 14, "r17.sv", 8, 16, "">, source_end_column = 16 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 14, "r17.sv", 8, 16, "">}> {
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 46 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 15, "r17.sv", 8, 16, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 16 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 15, "r17.sv", 8, 16, "">}> attributes {is_signed = true} {
                        }
                      }
                      talos.sv.statement.empty <{node_id = 47 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 16, "r17.sv", 8, 17, "">, source_end_column = 17 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 16, "r17.sv", 8, 17, "">}> {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 48 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 18, "r17.sv", 8, 44, "">, source_end_column = 44 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 18, "r17.sv", 8, 44, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 49 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 18, "r17.sv", 8, 43, "">, semantic_type = !talos.void, source_end_column = 43 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 18, "r17.sv", 8, 43, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s10.p::@s11.p}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "pre %0d", node_id = 50 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 27, "r17.sv", 8, 36, "">, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 36 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 27, "r17.sv", 8, 36, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 51 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 37, "r17.sv", 8, 42, "">, semantic_type = !talos.time, source_end_column = 42 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 37, "r17.sv", 8, 42, "">, subroutine_kind = 0 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s10.p::@s11.p}> attributes {is_signed = false} {
                        }
                      }
                    }
                    talos.sv.statement.timed <{node_id = 52 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 45, "r17.sv", 8, 49, "">, source_end_column = 49 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 45, "r17.sv", 8, 49, "">}> {
                      talos.sv.timing.cycle_delay <{node_id = 53 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 45, "r17.sv", 8, 48, "">, source_end_column = 48 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 45, "r17.sv", 8, 48, "">}> attributes {clocking_event_edge = 0 : i32, clocking_event_monitor, clocking_event_path = "top.cb", clocking_event_raw_edge = 3 : i32, clocking_event_raw_path = "top.clk", clocking_event_raw_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, clocking_event_symbol = @s2.$root::@s4.top::@s5.top::@s8.cb} {
                        talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 54 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 47, "r17.sv", 8, 48, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 48 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 47, "r17.sv", 8, 48, "">}> attributes {is_signed = true} {
                        }
                      }
                      talos.sv.statement.empty <{node_id = 55 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 48, "r17.sv", 8, 49, "">, source_end_column = 49 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 48, "r17.sv", 8, 49, "">}> {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 56 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 50, "r17.sv", 8, 77, "">, source_end_column = 77 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 50, "r17.sv", 8, 77, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 57 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 50, "r17.sv", 8, 76, "">, semantic_type = !talos.void, source_end_column = 76 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 50, "r17.sv", 8, 76, "">, subroutine_kind = 1 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s10.p::@s11.p}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "post %0d", node_id = 58 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 59, "r17.sv", 8, 69, "">, semantic_type = !talos.ranged_packed_array<63 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 69 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 59, "r17.sv", 8, 69, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 59 : i64, original_source_range = !talos.source_range<"r17.sv", 8, 70, "r17.sv", 8, 75, "">, semantic_type = !talos.time, source_end_column = 75 : i64, source_end_line = 8 : i64, source_file = "r17.sv", source_range = !talos.source_range<"r17.sv", 8, 70, "r17.sv", 8, 75, "">, subroutine_kind = 0 : i32, system_library_cell = "work.p", system_scope_path = "top.p", system_scope_symbol = @s2.$root::@s4.top::@s5.top::@s10.p::@s11.p}> attributes {is_signed = false} {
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

