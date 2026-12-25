// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: not talos-opt %s '--test-talos-edit-attributes=match={virtual_interface_access_direction = 1 : i32} set={virtual_interface_access_direction = 0 : i32}' '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --check-prefix=WRITE

// IEEE 1800-2023 25.5, 25.9: an event control or a wait statement only reads
// what it waits for, so that it can name an input of the modport of a virtual
// interface. An assignment to an input stays an error, after such waits too.
//
//   interface I;
//     bit clk;
//     bit [7:0] v;
//     bit ready;
//     modport monitor(input clk, input v, output ready);
//   endinterface
//   module top;
//     I ii();
//     virtual I.monitor vif;
//     initial begin
//       @(posedge vif.clk);
//       @(vif.v);
//       wait (vif.v);
//       vif.ready = 1;
//     end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[CLK:[0-9]+]] = simulation.context.storage %arg0[0] : !simulation.ref<i1>
// CHECK-DAG: simulation.context.storage %arg0[1] : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
// CHECK: simulation.suspend.edge posedge %{{[0-9]+}} to {{.*}} : !simulation.ref<i1>
// CHECK: simulation.suspend.change %{{[0-9]+}} to {{.*}} : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
// CHECK: simulation.suspend.change %{{[0-9]+}} to {{.*}}schedule.condition_wait{{.*}} : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>

// The assignment is the first statement with an error, in line 14.
// WRITE-NOT: error:
// WRITE: mw.sv:14:5: error: cannot write an input virtual-interface member

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64, original_source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"mw.sv", 7, 1, "mw.sv", 16, 10, "">, source_end_column = 10 : i64, source_end_line = 16 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 7, 1, "mw.sv", 16, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 17, 1, "">, source_end_column = 1 : i64, source_end_line = 17 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 17, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"mw.sv", 7, 8, "mw.sv", 7, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 7 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 7, 8, "mw.sv", 7, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"mw.sv", 7, 1, "mw.sv", 16, 10, "">, source_end_column = 10 : i64, source_end_line = 16 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 7, 1, "mw.sv", 16, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance @s6.ii <{hierarchical_name = "top.ii", is_uninstantiated = false, name = "ii", node_id = 6 : i64, original_source_range = !talos.source_range<"mw.sv", 8, 5, "mw.sv", 8, 9, "">, referenced_path = "I", referenced_symbol = @s0.I, source_end_column = 9 : i64, source_end_line = 8 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 8, 5, "mw.sv", 8, 9, "">}> {
          talos.sv.symbol.instance_body @s7.I <{hierarchical_name = "top.ii", name = "I", node_id = 7 : i64, original_source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.ii, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s8.clk <{hierarchical_name = "top.ii.clk", lifetime = 1 : i32, name = "clk", node_id = 8 : i64, original_source_range = !talos.source_range<"mw.sv", 2, 7, "mw.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 2, 7, "mw.sv", 2, 10, "">}> {
            }
            talos.sv.symbol.variable @s9.v <{hierarchical_name = "top.ii.v", lifetime = 1 : i32, name = "v", node_id = 9 : i64, original_source_range = !talos.source_range<"mw.sv", 3, 13, "mw.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 3, 13, "mw.sv", 3, 14, "">}> {
            }
            talos.sv.symbol.variable @s10.ready <{hierarchical_name = "top.ii.ready", lifetime = 1 : i32, name = "ready", node_id = 10 : i64, original_source_range = !talos.source_range<"mw.sv", 4, 7, "mw.sv", 4, 12, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 4, 7, "mw.sv", 4, 12, "">}> {
            }
            talos.sv.symbol.modport @s11.monitor <{hierarchical_name = "top.ii.monitor", name = "monitor", node_id = 11 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 11, "mw.sv", 5, 52, "">, source_end_column = 52 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 11, "mw.sv", 5, 52, "">}> {
              talos.sv.symbol.modport_port @s12.clk <{hierarchical_name = "top.ii.monitor.clk", name = "clk", node_id = 12 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">, referenced_path = "top.ii.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.ii::@s7.I::@s8.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.modport_port @s13.v <{hierarchical_name = "top.ii.monitor.v", name = "v", node_id = 14 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 37 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">}> attributes {direction = 0 : i32} {
                talos.sv.expression.named_value <{node_id = 15 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">, referenced_path = "top.ii.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.ii::@s7.I::@s9.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 37 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.symbol.modport_port @s14.ready <{hierarchical_name = "top.ii.monitor.ready", name = "ready", node_id = 16 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 51 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">}> attributes {direction = 1 : i32} {
                talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">, referenced_path = "top.ii.ready", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s6.ii::@s7.I::@s10.ready, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 51 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
        talos.sv.symbol.variable @s15.vif <{hierarchical_name = "top.vif", lifetime = 1 : i32, name = "vif", node_id = 18 : i64, original_source_range = !talos.source_range<"mw.sv", 9, 21, "mw.sv", 9, 24, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "monitor">, source_end_column = 24 : i64, source_end_line = 9 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 9, 21, "mw.sv", 9, 24, "">}> {
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 19 : i64, original_source_range = !talos.source_range<"mw.sv", 10, 3, "mw.sv", 15, 6, "">, procedure_kind = 0 : i32, source_end_column = 6 : i64, source_end_line = 15 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 10, 3, "mw.sv", 15, 6, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 20 : i64, original_source_range = !talos.source_range<"mw.sv", 10, 11, "mw.sv", 15, 6, "">, source_end_column = 6 : i64, source_end_line = 15 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 10, 11, "mw.sv", 15, 6, "">}> {
            talos.sv.statement.list <{node_id = 21 : i64, original_source_range = !talos.source_range<"mw.sv", 10, 11, "mw.sv", 15, 6, "">, source_end_column = 6 : i64, source_end_line = 15 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 10, 11, "mw.sv", 15, 6, "">}> {
              talos.sv.statement.timed <{node_id = 22 : i64, original_source_range = !talos.source_range<"mw.sv", 11, 5, "mw.sv", 11, 24, "">, source_end_column = 24 : i64, source_end_line = 11 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 11, 5, "mw.sv", 11, 24, "">}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 23 : i64, original_source_range = !talos.source_range<"mw.sv", 11, 7, "mw.sv", 11, 22, "">, source_end_column = 22 : i64, source_end_line = 11 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 11, 7, "mw.sv", 11, 22, "">}> {
                  talos.sv.expression.member_access <{node_id = 24 : i64, original_source_range = !talos.source_range<"mw.sv", 11, 15, "mw.sv", 11, 22, "">, referenced_path = "top.I.monitor.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s21.monitor::@s22.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 22 : i64, source_end_line = 11 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 11, 15, "mw.sv", 11, 22, "">}> attributes {is_signed = false, member_name = "clk", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "monitor"} {
                    talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"mw.sv", 11, 15, "mw.sv", 11, 18, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "monitor">, source_end_column = 18 : i64, source_end_line = 11 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 11, 15, "mw.sv", 11, 18, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.empty <{node_id = 26 : i64, original_source_range = !talos.source_range<"mw.sv", 11, 23, "mw.sv", 11, 24, "">, source_end_column = 24 : i64, source_end_line = 11 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 11, 23, "mw.sv", 11, 24, "">}> {
                }
              }
              talos.sv.statement.timed <{node_id = 27 : i64, original_source_range = !talos.source_range<"mw.sv", 12, 5, "mw.sv", 12, 14, "">, source_end_column = 14 : i64, source_end_line = 12 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 12, 5, "mw.sv", 12, 14, "">}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 28 : i64, original_source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 12, "">, source_end_column = 12 : i64, source_end_line = 12 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 12, "">}> {
                  talos.sv.expression.member_access <{node_id = 29 : i64, original_source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 12, "">, referenced_path = "top.I.monitor.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s21.monitor::@s23.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 12 : i64, source_end_line = 12 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 12, "">}> attributes {is_signed = false, member_name = "v", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "monitor"} {
                    talos.sv.expression.named_value <{node_id = 30 : i64, original_source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 10, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "monitor">, source_end_column = 10 : i64, source_end_line = 12 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 12, 7, "mw.sv", 12, 10, "">}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.empty <{node_id = 31 : i64, original_source_range = !talos.source_range<"mw.sv", 12, 13, "mw.sv", 12, 14, "">, source_end_column = 14 : i64, source_end_line = 12 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 12, 13, "mw.sv", 12, 14, "">}> {
                }
              }
              talos.sv.statement.wait <{node_id = 32 : i64, original_source_range = !talos.source_range<"mw.sv", 13, 5, "mw.sv", 13, 18, "">, source_end_column = 18 : i64, source_end_line = 13 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 13, 5, "mw.sv", 13, 18, "">}> {
                talos.sv.expression.member_access <{node_id = 33 : i64, original_source_range = !talos.source_range<"mw.sv", 13, 11, "mw.sv", 13, 16, "">, referenced_path = "top.I.monitor.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s21.monitor::@s23.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 16 : i64, source_end_line = 13 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 13, 11, "mw.sv", 13, 16, "">}> attributes {is_signed = false, member_name = "v", virtual_interface_access_direction = 0 : i32, virtual_interface_modport = "monitor"} {
                  talos.sv.expression.named_value <{node_id = 34 : i64, original_source_range = !talos.source_range<"mw.sv", 13, 11, "mw.sv", 13, 14, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "monitor">, source_end_column = 14 : i64, source_end_line = 13 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 13, 11, "mw.sv", 13, 14, "">}> attributes {is_signed = false} {
                  }
                }
                talos.sv.statement.empty <{node_id = 35 : i64, original_source_range = !talos.source_range<"mw.sv", 13, 17, "mw.sv", 13, 18, "">, source_end_column = 18 : i64, source_end_line = 13 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 13, 17, "mw.sv", 13, 18, "">}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 36 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 19, "">, source_end_column = 19 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 19, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 18, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 18 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 18, "">}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 38 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 14, "">, referenced_path = "top.I.monitor.ready", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s21.monitor::@s24.ready, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 14 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 14, "">}> attributes {is_signed = false, member_name = "ready", virtual_interface_access_direction = 1 : i32, virtual_interface_modport = "monitor"} {
                    talos.sv.expression.named_value <{node_id = 39 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 8, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s15.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "monitor">, source_end_column = 8 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 5, "mw.sv", 14, 8, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 40 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 17, "mw.sv", 14, 18, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 18 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 17, "mw.sv", 14, 18, "">}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 41 : i64, original_source_range = !talos.source_range<"mw.sv", 14, 17, "mw.sv", 14, 18, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 18 : i64, source_end_line = 14 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 14, 17, "mw.sv", 14, 18, "">}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.instance_body @s17.I <{hierarchical_name = "top.I", name = "I", node_id = 42 : i64, original_source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 1, 1, "mw.sv", 6, 13, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.ii, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.variable @s18.clk <{hierarchical_name = "top.I.clk", lifetime = 1 : i32, name = "clk", node_id = 43 : i64, original_source_range = !talos.source_range<"mw.sv", 2, 7, "mw.sv", 2, 10, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 10 : i64, source_end_line = 2 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 2, 7, "mw.sv", 2, 10, "">}> {
          }
          talos.sv.symbol.variable @s19.v <{hierarchical_name = "top.I.v", lifetime = 1 : i32, name = "v", node_id = 44 : i64, original_source_range = !talos.source_range<"mw.sv", 3, 13, "mw.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 3, 13, "mw.sv", 3, 14, "">}> {
          }
          talos.sv.symbol.variable @s20.ready <{hierarchical_name = "top.I.ready", lifetime = 1 : i32, name = "ready", node_id = 45 : i64, original_source_range = !talos.source_range<"mw.sv", 4, 7, "mw.sv", 4, 12, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 12 : i64, source_end_line = 4 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 4, 7, "mw.sv", 4, 12, "">}> {
          }
          talos.sv.symbol.modport @s21.monitor <{hierarchical_name = "top.I.monitor", name = "monitor", node_id = 46 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 11, "mw.sv", 5, 52, "">, source_end_column = 52 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 11, "mw.sv", 5, 52, "">}> {
            talos.sv.symbol.modport_port @s22.clk <{hierarchical_name = "top.I.monitor.clk", name = "clk", node_id = 47 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">}> attributes {direction = 0 : i32} {
              talos.sv.expression.named_value <{node_id = 48 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">, referenced_path = "top.I.clk", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s18.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 25, "mw.sv", 5, 28, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.symbol.modport_port @s23.v <{hierarchical_name = "top.I.monitor.v", name = "v", node_id = 49 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 37 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">}> attributes {direction = 0 : i32} {
              talos.sv.expression.named_value <{node_id = 50 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s19.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 37 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 36, "mw.sv", 5, 37, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.symbol.modport_port @s24.ready <{hierarchical_name = "top.I.monitor.ready", name = "ready", node_id = 51 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 51 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">}> attributes {direction = 1 : i32} {
              talos.sv.expression.named_value <{node_id = 52 : i64, original_source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">, referenced_path = "top.I.ready", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s17.I::@s20.ready, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 51 : i64, source_end_line = 5 : i64, source_file = "mw.sv", source_range = !talos.source_range<"mw.sv", 5, 46, "mw.sv", 5, 51, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

