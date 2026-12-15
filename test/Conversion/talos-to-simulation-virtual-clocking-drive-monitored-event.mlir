// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.10, 14.16: a zero-skew drive uses the clocking event of
// its time step. Through a virtual interface the drive helper receives the
// clocking block event of the selected instance, which the monitor of its
// iff clocking event triggers in the Observed region. After #0 no static
// record of that event is left, so the helper asks whether it has been
// triggered in this time step before it waits for one.
//
//   interface ifc(input bit clk);
//     bit en = 1;
//     logic q = 0;
//     clocking cb @(posedge clk iff en); output q; endclocking
//   endinterface
//   module top;
//     bit clk;
//     ifc i(clk);
//     virtual ifc v = i;
//     initial begin @(v.cb); #0; v.cb.q <= 1; end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_4.$clocking_output.42(
// CHECK: %[[OCCURRED:.+]] = simulation.event.triggered %arg2
// CHECK-NEXT: cf.cond_br %[[OCCURRED]], ^[[DRIVE:bb[0-9]+]], ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK-NEXT: simulation.suspend.event %arg2 to ^[[DRIVE]]
// CHECK: ^[[DRIVE]]:
// CHECK: simulation.nba.enqueue

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.ifc <{definition_kind = 1 : i32, hierarchical_name = "ifc", name = "ifc", node_id = 0 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">, source_end_column = 13 : i64, source_end_line = 5 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"t2.sv", 6, 1, "t2.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 6, 1, "t2.sv", 11, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 12, 1, "">, source_end_column = 1 : i64, source_end_line = 12 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 12, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"t2.sv", 6, 8, "t2.sv", 6, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 6 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 6, 8, "t2.sv", 6, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"t2.sv", 6, 1, "t2.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 6, 1, "t2.sv", 11, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, original_source_range = !talos.source_range<"t2.sv", 7, 7, "t2.sv", 7, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 7 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 7, 7, "t2.sv", 7, 10, "">}> {
        }
        talos.sv.symbol.instance @s7.i <{hierarchical_name = "top.i", is_uninstantiated = false, name = "i", node_id = 7 : i64, original_source_range = !talos.source_range<"t2.sv", 8, 7, "t2.sv", 8, 13, "">, referenced_path = "ifc", referenced_symbol = @s0.ifc, source_end_column = 13 : i64, source_end_line = 8 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 8, 7, "t2.sv", 8, 13, "">}> {
          talos.sv.port.connection <{actual_is_constant = false, direction = 0 : i32, formal_name = "clk", formal_ordinal = 0 : i64, formal_path = "top.i.clk", formal_symbol = @s2.$root::@s4.top::@s5.top::@s7.i::@s8.ifc::@s9.clk, formal_type = !talos.integral<1, false, false, 0 : 0, bit>, internal_path = "top.i.clk", internal_symbol = @s2.$root::@s4.top::@s5.top::@s7.i::@s8.ifc::@s10.clk, is_ansi = true, is_net = true, node_id = 8 : i64, provenance = 0 : i32}> attributes {driven_only_by_input_port} {
          } {
            talos.sv.expression.named_value <{node_id = 9 : i64, original_source_range = !talos.source_range<"t2.sv", 8, 9, "t2.sv", 8, 12, "">, referenced_path = "top.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 12 : i64, source_end_line = 8 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 8, 9, "t2.sv", 8, 12, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.instance_body @s8.ifc <{hierarchical_name = "top.i", name = "ifc", node_id = 10 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">, source_end_column = 13 : i64, source_end_line = 5 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "ifc", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s7.i, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.port @s9.clk <{direction = 0 : i32, hierarchical_name = "top.i.clk", name = "clk", node_id = 11 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 1 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">}> {
            }
            talos.sv.symbol.net @s10.clk <{hierarchical_name = "top.i.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 12 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 1 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">}> attributes {inferred_input_net} {
            }
            talos.sv.symbol.variable @s11.en <{hierarchical_name = "top.i.en", lifetime = 1 : i32, name = "en", node_id = 13 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 7, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 7, "t2.sv", 2, 13, "">}> {
              talos.sv.expression.conversion <{node_id = 14 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 15 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.symbol.variable @s12.q <{hierarchical_name = "top.i.q", lifetime = 1 : i32, name = "q", node_id = 16 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 9, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 9, "t2.sv", 3, 14, "">}> {
              talos.sv.expression.conversion <{node_id = 17 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
                talos.sv.expression.conversion <{node_id = 18 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {folded_constant = "0", is_implicit = true, is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 19 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.symbol.clocking_block @s13.cb <{hierarchical_name = "top.i.cb", is_default = false, is_global = false, name = "cb", node_id = 20 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 3, "t2.sv", 4, 59, "">, source_end_column = 59 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 3, "t2.sv", 4, 59, "">}> attributes {clocking_event_monitor} {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 21 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 17, "t2.sv", 4, 35, "">, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 17, "t2.sv", 4, 35, "">}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 25, "t2.sv", 4, 28, "">, referenced_path = "top.i.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.i::@s8.ifc::@s10.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 25, "t2.sv", 4, 28, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.named_value <{node_id = 23 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 33, "t2.sv", 4, 35, "">, referenced_path = "top.i.en", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.i::@s8.ifc::@s11.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 33, "t2.sv", 4, 35, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.clock_var @s14.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.i.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 24 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 46 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">, referenced_path = "top.i.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.i::@s8.ifc::@s12.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 46 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s15.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 26 : i64, original_source_range = !talos.source_range<"t2.sv", 9, 15, "t2.sv", 9, 20, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.i, "">, source_end_column = 20 : i64, source_end_line = 9 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 9, 15, "t2.sv", 9, 20, "">}> {
          talos.sv.expression.arbitrary_symbol <{node_id = 27 : i64, original_source_range = !talos.source_range<"t2.sv", 9, 19, "t2.sv", 9, 20, "">, referenced_path = "top.i", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s7.i, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.i, "">, source_end_column = 20 : i64, source_end_line = 9 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 9, 19, "t2.sv", 9, 20, "">}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 28 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 3, "t2.sv", 10, 46, "">, procedure_kind = 0 : i32, source_end_column = 46 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 3, "t2.sv", 10, 46, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 29 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 11, "t2.sv", 10, 46, "">, source_end_column = 46 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 11, "t2.sv", 10, 46, "">}> {
            talos.sv.statement.list <{node_id = 30 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 11, "t2.sv", 10, 46, "">, source_end_column = 46 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 11, "t2.sv", 10, 46, "">}> {
              talos.sv.statement.timed <{node_id = 31 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 17, "t2.sv", 10, 25, "">, source_end_column = 25 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 17, "t2.sv", 10, 25, "">}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 32 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 23, "">, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 23, "">}> {
                  talos.sv.expression.member_access <{node_id = 33 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 23, "">, referenced_path = "top.ifc.cb", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.ifc::@s22.cb, semantic_type = !talos.void, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 23, "">}> attributes {is_signed = false, member_name = "cb", virtual_interface_clock_event_edge = 0 : i32, virtual_interface_clock_event_monitor, virtual_interface_clock_member = "cb", virtual_interface_clock_raw_event_edge = 1 : i32, virtual_interface_clock_raw_member = "clk", virtual_interface_clocking_block_event} {
                    talos.sv.expression.named_value <{node_id = 34 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 20, "">, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.i, "">, source_end_column = 20 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 19, "t2.sv", 10, 20, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.empty <{node_id = 35 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 24, "t2.sv", 10, 25, "">, source_end_column = 25 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 24, "t2.sv", 10, 25, "">}> {
                }
              }
              talos.sv.statement.timed <{node_id = 36 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 26, "t2.sv", 10, 29, "">, source_end_column = 29 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 26, "t2.sv", 10, 29, "">}> {
                talos.sv.timing.delay <{node_id = 37 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 26, "t2.sv", 10, 28, "">, source_end_column = 28 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 26, "t2.sv", 10, 28, "">}> {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 38 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 27, "t2.sv", 10, 28, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 28 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 27, "t2.sv", 10, 28, "">}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 39 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 28, "t2.sv", 10, 29, "">, source_end_column = 29 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 28, "t2.sv", 10, 29, "">}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 40 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 42, "">, source_end_column = 42 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 42, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 41 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 41, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 41 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 41, "">}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 42 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 36, "">, referenced_path = "top.ifc.cb.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.ifc::@s22.cb::@s23.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 36 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 36, "">}> attributes {is_signed = false, member_name = "q", virtual_interface_access_direction = 1 : i32, virtual_interface_clock_event_edge = 0 : i32, virtual_interface_clock_event_monitor, virtual_interface_clock_input_skew_edge = 0 : i32, virtual_interface_clock_input_skew_one_step, virtual_interface_clock_member = "cb", virtual_interface_clock_output_skew_delay = "0", virtual_interface_clock_output_skew_edge = 0 : i32, virtual_interface_clock_raw_event_edge = 1 : i32, virtual_interface_clock_raw_member = "clk", virtual_interface_clock_time_precision_fs = 1000000 : i64, virtual_interface_clock_time_unit_fs = 1000000 : i64, virtual_interface_clocking, virtual_interface_clocking_block = "cb", virtual_interface_clocking_signal_member = "q"} {
                    talos.sv.expression.named_value <{node_id = 43 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 31, "">, referenced_path = "top.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.v, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s7.i, "">, source_end_column = 31 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 30, "t2.sv", 10, 31, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 44 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 41 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.conversion <{node_id = 45 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>, source_end_column = 41 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">}> attributes {folded_constant = "1", is_implicit = true, is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 46 : i64, original_source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 41 : i64, source_end_line = 10 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 10, 40, "t2.sv", 10, 41, "">}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s17.ifc <{hierarchical_name = "top.ifc", name = "ifc", node_id = 47 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">, source_end_column = 13 : i64, source_end_line = 5 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 1, "t2.sv", 5, 13, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "ifc", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s7.i, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.port @s18.clk <{direction = 0 : i32, hierarchical_name = "top.ifc.clk", name = "clk", node_id = 48 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 1 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">}> {
          }
          talos.sv.symbol.net @s19.clk <{hierarchical_name = "top.ifc.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 49 : i64, original_source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 1 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 1, 25, "t2.sv", 1, 28, "">}> attributes {inferred_input_net} {
          }
          talos.sv.symbol.variable @s20.en <{hierarchical_name = "top.ifc.en", lifetime = 1 : i32, name = "en", node_id = 50 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 7, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 7, "t2.sv", 2, 13, "">}> {
            talos.sv.expression.conversion <{node_id = 51 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 52 : i64, original_source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 13 : i64, source_end_line = 2 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 2, 12, "t2.sv", 2, 13, "">}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s21.q <{hierarchical_name = "top.ifc.q", lifetime = 1 : i32, name = "q", node_id = 53 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 9, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 9, "t2.sv", 3, 14, "">}> {
            talos.sv.expression.conversion <{node_id = 54 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {folded_constant = "1'b0", is_implicit = true, is_signed = false} {
              talos.sv.expression.conversion <{node_id = 55 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, true, true, 0 : 0, logic>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {folded_constant = "0", is_implicit = true, is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 56 : i64, original_source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 3, 13, "t2.sv", 3, 14, "">}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.clocking_block @s22.cb <{hierarchical_name = "top.ifc.cb", is_default = false, is_global = false, name = "cb", node_id = 57 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 3, "t2.sv", 4, 59, "">, source_end_column = 59 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 3, "t2.sv", 4, 59, "">}> attributes {clocking_event_monitor} {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 58 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 17, "t2.sv", 4, 35, "">, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 17, "t2.sv", 4, 35, "">}> {
              talos.sv.expression.named_value <{node_id = 59 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 25, "t2.sv", 4, 28, "">, referenced_path = "top.ifc.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.ifc::@s19.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 25, "t2.sv", 4, 28, "">}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 60 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 33, "t2.sv", 4, 35, "">, referenced_path = "top.ifc.en", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.ifc::@s20.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 35 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 33, "t2.sv", 4, 35, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.symbol.clock_var @s23.q <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.ifc.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 61 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 46 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">}> {
              talos.sv.expression.named_value <{node_id = 62 : i64, original_source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">, referenced_path = "top.ifc.q", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.ifc::@s21.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 46 : i64, source_end_line = 4 : i64, source_file = "t2.sv", source_range = !talos.source_range<"t2.sv", 4, 45, "t2.sv", 4, 46, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

