// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.3, 25.9: a wait statement also ends when the member changes
// that its condition reads through a virtual interface, and not only when
// another instance is assigned to the variable. This holds as well where only
// one instance exists that the variable can hold.
//
//   interface I;
//     bit [7:0] v;
//   endinterface
//   module top;
//     I ii();
//     virtual I vif;
//     bit z;
//     initial wait (vif.v == 1);
//     initial wait (vif.v[0] || z);
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[VIF:arg[0-9]+]]: {{[^{]+}} {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}
// CHECK: %[[V:[0-9]+]] = simulation.context.storage %{{arg[0-9]+}}[0]
// CHECK-NOT: simulation.suspend.change
// CHECK: %[[O:[0-9]+]] = simulation.observer.bind @{{.+}} values(%[[VIF]], %[[VIF]], %[[V]] : {{.+}}) captures 1
// CHECK: simulation.suspend.observe %[[O]],

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[VIF:arg[0-9]+]]: {{[^{]+}} {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %[[Z:arg[0-9]+]]:
// CHECK: %[[V:[0-9]+]] = simulation.context.storage %{{arg[0-9]+}}[0]
// CHECK-NOT: simulation.suspend.any
// CHECK: %[[O:[0-9]+]] = simulation.observer.bind @{{.+}} values(%[[VIF]], %[[Z]], %[[VIF]], %[[Z]], %[[V]] : {{.+}}) captures 2
// CHECK: simulation.suspend.observe %[[O]],

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.I <{definition_kind = 1 : i32, hierarchical_name = "I", name = "I", node_id = 0 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 4, 1, "../as/wv.sv", 10, 10, "">, source_end_column = 10 : i64, source_end_line = 10 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 4, 1, "../as/wv.sv", 10, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 11, 1, "">, source_end_column = 1 : i64, source_end_line = 11 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 11, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 4, 8, "../as/wv.sv", 4, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 4 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 4, 8, "../as/wv.sv", 4, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 4, 1, "../as/wv.sv", 10, 10, "">, source_end_column = 10 : i64, source_end_line = 10 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 4, 1, "../as/wv.sv", 10, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance @s6.ii <{hierarchical_name = "top.ii", is_uninstantiated = false, name = "ii", node_id = 6 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 5, 5, "../as/wv.sv", 5, 9, "">, referenced_path = "I", referenced_symbol = @s0.I, source_end_column = 9 : i64, source_end_line = 5 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 5, 5, "../as/wv.sv", 5, 9, "">}> {
          talos.sv.symbol.instance_body @s7.I <{hierarchical_name = "top.ii", name = "I", node_id = 7 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.ii, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s8.v <{hierarchical_name = "top.ii.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 2, 13, "../as/wv.sv", 2, 14, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 2 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 2, 13, "../as/wv.sv", 2, 14, "">}> {
            }
          }
        }
        talos.sv.symbol.variable @s9.vif <{hierarchical_name = "top.vif", lifetime = 1 : i32, name = "vif", node_id = 9 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 6, 13, "../as/wv.sv", 6, 16, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "">, source_end_column = 16 : i64, source_end_line = 6 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 6, 13, "../as/wv.sv", 6, 16, "">}> {
        }
        talos.sv.symbol.variable @s10.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 10 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 7, 7, "../as/wv.sv", 7, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 7 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 7, 7, "../as/wv.sv", 7, 8, "">}> {
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 3, "../as/wv.sv", 8, 29, "">, procedure_kind = 0 : i32, source_end_column = 29 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 3, "../as/wv.sv", 8, 29, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 12 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 11, "../as/wv.sv", 8, 29, "">, source_end_column = 29 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 11, "../as/wv.sv", 8, 29, "">}> {
            talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, original_source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 27, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 27 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 27, "">}> attributes {is_signed = false} {
              talos.sv.expression.conversion <{node_id = 14 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 22, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 22 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 22, "">}> attributes {is_implicit = true, is_signed = false} {
                talos.sv.expression.member_access <{node_id = 15 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 22, "">, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.I::@s14.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 22 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 22, "">}> attributes {is_signed = false, member_name = "v"} {
                  talos.sv.expression.named_value <{node_id = 16 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 20, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "">, source_end_column = 20 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 17, "../as/wv.sv", 8, 20, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.expression.conversion <{node_id = 17 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 26, "../as/wv.sv", 8, 27, "">, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 27 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 26, "../as/wv.sv", 8, 27, "">}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 26, "../as/wv.sv", 8, 27, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 27 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 26, "../as/wv.sv", 8, 27, "">}> attributes {is_signed = true} {
                }
              }
            }
            talos.sv.statement.empty <{node_id = 19 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 8, 28, "../as/wv.sv", 8, 29, "">, source_end_column = 29 : i64, source_end_line = 8 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 8, 28, "../as/wv.sv", 8, 29, "">}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 20 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 3, "../as/wv.sv", 9, 32, "">, procedure_kind = 0 : i32, source_end_column = 32 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 3, "../as/wv.sv", 9, 32, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 21 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 11, "../as/wv.sv", 9, 32, "">, source_end_column = 32 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 11, "../as/wv.sv", 9, 32, "">}> {
            talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 20 : i32, original_source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 30, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 30 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 30, "">}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 23 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 25, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 25 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 25, "">}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 24 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 22, "">, referenced_path = "top.I.v", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s13.I::@s14.v, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 22 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 22, "">}> attributes {is_signed = false, member_name = "v"} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 20, "">, referenced_path = "top.vif", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s9.vif, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.ii, "">, source_end_column = 20 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 17, "../as/wv.sv", 9, 20, "">}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 26 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 23, "../as/wv.sv", 9, 24, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 24 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 23, "../as/wv.sv", 9, 24, "">}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.named_value <{node_id = 27 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 29, "../as/wv.sv", 9, 30, "">, referenced_path = "top.z", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.z, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 30 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 29, "../as/wv.sv", 9, 30, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 28 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 9, 31, "../as/wv.sv", 9, 32, "">, source_end_column = 32 : i64, source_end_line = 9 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 9, 31, "../as/wv.sv", 9, 32, "">}> {
            }
          }
        }
        talos.sv.symbol.instance_body @s13.I <{hierarchical_name = "top.I", name = "I", node_id = 29 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">, source_end_column = 13 : i64, source_end_line = 3 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 1, 1, "../as/wv.sv", 3, 13, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "I", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.ii, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.variable @s14.v <{hierarchical_name = "top.I.v", lifetime = 1 : i32, name = "v", node_id = 30 : i64, original_source_range = !talos.source_range<"../as/wv.sv", 2, 13, "../as/wv.sv", 2, 14, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 2 : i64, source_file = "../as/wv.sv", source_range = !talos.source_range<"../as/wv.sv", 2, 13, "../as/wv.sv", 2, 14, "">}> {
          }
        }
      }
    }
  }
}

