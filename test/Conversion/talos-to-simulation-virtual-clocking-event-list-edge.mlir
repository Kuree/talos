// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A virtual interface clocking block event in an event list waits for the
// edge of its clock that the block's event names, not for any change of the
// clock (IEEE 1800-2023 14.10). Edge kind 1 is posedge.
//
//   interface bus_if(input wire clk);
//     clocking cb @(posedge clk); endclocking
//   endinterface
//   module top;
//     bit clk, reset;
//     bus_if bus(clk);
//     virtual bus_if vif;
//     initial begin
//       vif=bus;
//       repeat (3) begin @(vif.cb or posedge reset); $display("%0d",$time); end
//     end
//     initial begin #1 reset=1; #2 clk=1; #2 clk=0; #2 clk=1; end
//   endmodule

// CHECK: simulation.suspend.observe {{.*}} edges [1, 1] indices [-1, -1]{{.*}}schedule.block_event_clauses = array<i32: 0>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.bus_if <{definition_kind = 1 : i32, hierarchical_name = "bus_if", name = "bus_if", node_id = 0 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"r19.sv", 4, 1, "r19.sv", 13, 10, "">, source_end_column = 10 : i64, source_end_line = 13 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 4, 1, "r19.sv", 13, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 17, 1, "">, source_end_column = 1 : i64, source_end_line = 17 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 17, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"r19.sv", 4, 8, "r19.sv", 4, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 4 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 4, 8, "r19.sv", 4, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"r19.sv", 4, 1, "r19.sv", 13, 10, "">, source_end_column = 10 : i64, source_end_line = 13 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 4, 1, "r19.sv", 13, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"r19.sv", 5, 7, "r19.sv", 5, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 5 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 5, 7, "r19.sv", 5, 10, "">}> {
        }
        talos.sv.symbol.variable @s7.reset <{hierarchical_name = "top.reset", lifetime = 1 : i32, name = "reset", node_id = 7 : i64, original_source_range = !talos.source_range<"r19.sv", 5, 12, "r19.sv", 5, 17, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 5 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 5, 12, "r19.sv", 5, 17, "">}> {
        }
        talos.sv.symbol.instance @s8.bus <{hierarchical_name = "top.bus", is_uninstantiated = false, name = "bus", node_id = 8 : i64, original_source_range = !talos.source_range<"r19.sv", 6, 10, "r19.sv", 6, 18, "">, referenced_path = "bus_if", referenced_symbol = @s0.bus_if, source_end_column = 18 : i64, source_end_line = 6 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 6, 10, "r19.sv", 6, 18, "">}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "clk", formal_ordinal = 0 : i64, formal_path = "top.bus.clk", formal_symbol = @s2.$root::@s4.top::@s5.top::@s8.bus::@s9.bus_if::@s10.clk, formal_type = !talos.integral<1, false, true, 0 : 0, logic>, internal_path = "top.bus.clk", internal_symbol = @s2.$root::@s4.top::@s5.top::@s8.bus::@s9.bus_if::@s11.clk, is_ansi = true, is_net = true, node_id = 9 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.conversion <{node_id = 10 : i64, original_source_range = !talos.source_range<"r19.sv", 6, 14, "r19.sv", 6, 17, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 17 : i64, source_end_line = 6 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 6, 14, "r19.sv", 6, 17, "">}> attributes {is_implicit = true, is_signed = false} {
              talos.sv.expression.named_value <{node_id = 11 : i64, original_source_range = !talos.source_range<"r19.sv", 6, 14, "r19.sv", 6, 17, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 17 : i64, source_end_line = 6 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 6, 14, "r19.sv", 6, 17, "">}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.instance_body @s9.bus_if <{hierarchical_name = "top.bus", name = "bus_if", node_id = 12 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "bus_if", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s8.bus, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.port @s10.clk <{direction = 0 : i32, hierarchical_name = "top.bus.clk", name = "clk", node_id = 13 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 32 : i64, source_end_line = 1 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">}> {
            }
            talos.sv.symbol.net @s11.clk <{hierarchical_name = "top.bus.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 14 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 32 : i64, source_end_line = 1 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">}> {
            }
            talos.sv.symbol.clocking_block @s12.cb <{hierarchical_name = "top.bus.cb", is_default = false, is_global = false, name = "cb", node_id = 15 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 3, "r19.sv", 2, 42, "">, source_end_column = 42 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 3, "r19.sv", 2, 42, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 16 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 17, "r19.sv", 2, 28, "">, source_end_column = 28 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 17, "r19.sv", 2, 28, "">}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 25, "r19.sv", 2, 28, "">, referenced_path = "top.bus.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.bus::@s9.bus_if::@s11.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 28 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 25, "r19.sv", 2, 28, "">}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s13.vif <{hierarchical_name = "top.vif", lifetime = 1 : i32, name = "vif", node_id = 18 : i64, original_source_range = !talos.source_range<"r19.sv", 7, 18, "r19.sv", 7, 21, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s8.bus, "">, source_end_column = 21 : i64, source_end_line = 7 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 7, 18, "r19.sv", 7, 21, "">}> {
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 19 : i64, original_source_range = !talos.source_range<"r19.sv", 8, 3, "r19.sv", 11, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 8, 3, "r19.sv", 11, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 20 : i64, original_source_range = !talos.source_range<"r19.sv", 8, 11, "r19.sv", 11, 6, "">, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 8, 11, "r19.sv", 11, 6, "">}> {
            talos.sv.statement.list <{node_id = 21 : i64, original_source_range = !talos.source_range<"r19.sv", 8, 11, "r19.sv", 11, 6, "">, source_end_column = 6 : i64, source_end_line = 11 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 8, 11, "r19.sv", 11, 6, "">}> {
              talos.sv.statement.expression_statement <{node_id = 22 : i64, original_source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 13, "">, source_end_column = 13 : i64, source_end_line = 9 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 13, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, original_source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 12, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s8.bus, "">, source_end_column = 12 : i64, source_end_line = 9 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 12, "">}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 24 : i64, original_source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 8, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s8.bus, "">, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 9, 5, "r19.sv", 9, 8, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.arbitrary_symbol <{node_id = 25 : i64, original_source_range = !talos.source_range<"r19.sv", 9, 9, "r19.sv", 9, 12, "">, referenced_path = "top.bus", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s8.bus, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s8.bus, "">, source_end_column = 12 : i64, source_end_line = 9 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 9, 9, "r19.sv", 9, 12, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.repeat_loop <{node_id = 26 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 5, "r19.sv", 10, 76, "">, source_end_column = 76 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 5, "r19.sv", 10, 76, "">}> {
                talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 27 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 13, "r19.sv", 10, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 13, "r19.sv", 10, 14, "">}> attributes {is_signed = true} {
                }
                talos.sv.statement.block <{node_id = 28 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 16, "r19.sv", 10, 76, "">, source_end_column = 76 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 16, "r19.sv", 10, 76, "">}> {
                  talos.sv.statement.list <{node_id = 29 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 16, "r19.sv", 10, 76, "">, source_end_column = 76 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 16, "r19.sv", 10, 76, "">}> {
                    talos.sv.statement.timed <{node_id = 30 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 22, "r19.sv", 10, 49, "">, source_end_column = 49 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 22, "r19.sv", 10, 49, "">}> {
                      talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 31 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 23, "r19.sv", 10, 48, "">, source_end_column = 48 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 23, "r19.sv", 10, 48, "">}> {
                        talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 32 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 30, "">, source_end_column = 30 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 30, "">}> {
                          talos.sv.expression.member_access <{node_id = 33 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 30, "">, referenced_path = "top.bus_if.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.bus_if::@s19.cb, semantic_type = !talos.void, source_end_column = 30 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 30, "">}> attributes {is_signed = false, member_name = "cb", virtual_interface_clock_event_edge = 1 : i32, virtual_interface_clock_member = "clk", virtual_interface_clocking_block_event} {
                            talos.sv.expression.named_value <{node_id = 34 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 27, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s8.bus, "">, source_end_column = 27 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 24, "r19.sv", 10, 27, "">}> attributes {is_signed = false} {
                            }
                          }
                        }
                        talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 35 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 34, "r19.sv", 10, 47, "">, source_end_column = 47 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 34, "r19.sv", 10, 47, "">}> {
                          talos.sv.expression.named_value <{node_id = 36 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 42, "r19.sv", 10, 47, "">, referenced_path = "top.reset", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.reset, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 47 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 42, "r19.sv", 10, 47, "">}> attributes {is_signed = false} {
                          }
                        }
                      }
                      talos.sv.statement.empty <{node_id = 37 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 48, "r19.sv", 10, 49, "">, source_end_column = 49 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 48, "r19.sv", 10, 49, "">}> {
                      }
                    }
                    talos.sv.statement.expression_statement <{node_id = 38 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 50, "r19.sv", 10, 72, "">, source_end_column = 72 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 50, "r19.sv", 10, 72, "">}> {
                      talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 39 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 50, "r19.sv", 10, 71, "">, semantic_type = !talos.void, source_end_column = 71 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 50, "r19.sv", 10, 71, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s2.$root::@s4.top::@s5.top}> attributes {is_signed = false} {
                        talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 40 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 59, "r19.sv", 10, 64, "">, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 64 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 59, "r19.sv", 10, 64, "">}> attributes {is_signed = false} {
                        }
                        talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$time", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 41 : i64, original_source_range = !talos.source_range<"r19.sv", 10, 65, "r19.sv", 10, 70, "">, semantic_type = !talos.time, source_end_column = 70 : i64, source_end_line = 10 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 10, 65, "r19.sv", 10, 70, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s2.$root::@s4.top::@s5.top}> attributes {is_signed = false} {
                        }
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 42 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 3, "r19.sv", 12, 62, "">, procedure_kind = 0 : i32, source_end_column = 62 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 3, "r19.sv", 12, 62, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 43 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 11, "r19.sv", 12, 62, "">, source_end_column = 62 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 11, "r19.sv", 12, 62, "">}> {
            talos.sv.statement.list <{node_id = 44 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 11, "r19.sv", 12, 62, "">, source_end_column = 62 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 11, "r19.sv", 12, 62, "">}> {
              talos.sv.statement.timed <{node_id = 45 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 17, "r19.sv", 12, 28, "">, source_end_column = 28 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 17, "r19.sv", 12, 28, "">}> {
                talos.sv.timing.delay <{node_id = 46 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 17, "r19.sv", 12, 19, "">, source_end_column = 19 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 17, "r19.sv", 12, 19, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 47 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 18, "r19.sv", 12, 19, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 19 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 18, "r19.sv", 12, 19, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 48 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 28, "">, source_end_column = 28 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 28, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 27, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 27 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 27, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 50 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 25, "">, referenced_path = "top.reset", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.reset, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 20, "r19.sv", 12, 25, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 51 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 26, "r19.sv", 12, 27, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 27 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 26, "r19.sv", 12, 27, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 52 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 26, "r19.sv", 12, 27, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 27 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 26, "r19.sv", 12, 27, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 53 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 29, "r19.sv", 12, 38, "">, source_end_column = 38 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 29, "r19.sv", 12, 38, "">}> {
                talos.sv.timing.delay <{node_id = 54 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 29, "r19.sv", 12, 31, "">, source_end_column = 31 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 29, "r19.sv", 12, 31, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 55 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 30, "r19.sv", 12, 31, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 31 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 30, "r19.sv", 12, 31, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 56 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 38, "">, source_end_column = 38 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 38, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 57 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 37, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 37 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 37, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 58 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 35, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 32, "r19.sv", 12, 35, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 59 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 36, "r19.sv", 12, 37, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 37 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 36, "r19.sv", 12, 37, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 60 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 36, "r19.sv", 12, 37, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 37 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 36, "r19.sv", 12, 37, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 61 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 39, "r19.sv", 12, 48, "">, source_end_column = 48 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 39, "r19.sv", 12, 48, "">}> {
                talos.sv.timing.delay <{node_id = 62 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 39, "r19.sv", 12, 41, "">, source_end_column = 41 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 39, "r19.sv", 12, 41, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 63 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 40, "r19.sv", 12, 41, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 41 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 40, "r19.sv", 12, 41, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 64 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 48, "">, source_end_column = 48 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 48, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 65 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 47, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 47 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 47, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 66 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 45, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 45 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 42, "r19.sv", 12, 45, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 67 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 46, "r19.sv", 12, 47, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 47 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 46, "r19.sv", 12, 47, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 68 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 46, "r19.sv", 12, 47, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 47 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 46, "r19.sv", 12, 47, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 69 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 49, "r19.sv", 12, 58, "">, source_end_column = 58 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 49, "r19.sv", 12, 58, "">}> {
                talos.sv.timing.delay <{node_id = 70 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 49, "r19.sv", 12, 51, "">, source_end_column = 51 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 49, "r19.sv", 12, 51, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 71 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 50, "r19.sv", 12, 51, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 51 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 50, "r19.sv", 12, 51, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 72 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 58, "">, source_end_column = 58 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 58, "">}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 73 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 57, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 57 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 57, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 74 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 55, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 55 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 52, "r19.sv", 12, 55, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 75 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 56, "r19.sv", 12, 57, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 57 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 56, "r19.sv", 12, 57, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 76 : i64, original_source_range = !talos.source_range<"r19.sv", 12, 56, "r19.sv", 12, 57, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 57 : i64, source_end_line = 12 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 12, 56, "r19.sv", 12, 57, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s16.bus_if <{hierarchical_name = "top.bus_if", name = "bus_if", node_id = 77 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 1, "r19.sv", 3, 13, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "bus_if", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s8.bus, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.port @s17.clk <{direction = 0 : i32, hierarchical_name = "top.bus_if.clk", name = "clk", node_id = 78 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 32 : i64, source_end_line = 1 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">}> {
          }
          talos.sv.symbol.net @s18.clk <{hierarchical_name = "top.bus_if.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 79 : i64, original_source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 32 : i64, source_end_line = 1 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 1, 29, "r19.sv", 1, 32, "">}> {
          }
          talos.sv.symbol.clocking_block @s19.cb <{hierarchical_name = "top.bus_if.cb", is_default = false, is_global = false, name = "cb", node_id = 80 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 3, "r19.sv", 2, 42, "">, source_end_column = 42 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 3, "r19.sv", 2, 42, "">}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 81 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 17, "r19.sv", 2, 28, "">, source_end_column = 28 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 17, "r19.sv", 2, 28, "">}> {
              talos.sv.expression.named_value <{node_id = 82 : i64, original_source_range = !talos.source_range<"r19.sv", 2, 25, "r19.sv", 2, 28, "">, referenced_path = "top.bus_if.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.bus_if::@s18.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 28 : i64, source_end_line = 2 : i64, source_file = "r19.sv", source_range = !talos.source_range<"r19.sv", 2, 25, "r19.sv", 2, 28, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

