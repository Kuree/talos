// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2, 25.9: a wait condition watches the members that a
// function reads through a virtual interface, in every instance. The function
// itself reads h.a. The process that it starts with fork ... join_none reads and
// writes h.b (9.3.2), which is no operand: watching it, too, would start another
// such process for each change.
//
//   interface bus; bit a, b; endinterface
//   module top;
//     bus u();
//     virtual bus h;
//     function automatic bit f(bit y);
//       fork h.b = ~h.b; join_none
//       return y || h.a;
//     endfunction
//     bit g;
//     initial wait (f(g));
//   endmodule

// The condition has two captures, h and g, and watches these and u.a.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[H:arg[0-9]+]]: {{[^{]+}} {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %[[G:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 3 : i64}
// CHECK: %[[A:[0-9]+]] = simulation.context.storage %{{arg[0-9]+}}[0]
// CHECK: simulation.observer.bind @{{.+}} values(%[[H]], %[[G]], %[[H]], %[[G]], %[[A]], %{{[0-9]+}} : {{.+}}, !simulation.managed_watch) captures 2

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.bus <{definition_kind = 1 : i32, hierarchical_name = "bus", name = "bus", node_id = 0 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">, source_end_column = 38 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.definition @s1.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 1 : i64, original_source_range = !talos.source_range<"c5.sv", 2, 1, "c5.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 2, 1, "c5.sv", 11, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s2.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 2 : i64}> {
    talos.sv.symbol.compilation_unit @s3 <{hierarchical_name = "$unit", node_id = 3 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 12, 1, "">, source_end_column = 1 : i64, source_end_line = 12 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 12, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s4.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"c5.sv", 2, 8, "c5.sv", 2, 8, "">, referenced_path = "top", referenced_symbol = @s1.top, source_end_column = 8 : i64, source_end_line = 2 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 2, 8, "c5.sv", 2, 8, "">}> {
      talos.sv.symbol.instance_body @s5.top <{hierarchical_name = "top", name = "top", node_id = 5 : i64, original_source_range = !talos.source_range<"c5.sv", 2, 1, "c5.sv", 11, 10, "">, source_end_column = 10 : i64, source_end_line = 11 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 2, 1, "c5.sv", 11, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.instance @s6.u <{hierarchical_name = "top.u", is_uninstantiated = false, name = "u", node_id = 6 : i64, original_source_range = !talos.source_range<"c5.sv", 3, 7, "c5.sv", 3, 10, "">, referenced_path = "bus", referenced_symbol = @s0.bus, source_end_column = 10 : i64, source_end_line = 3 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 3, 7, "c5.sv", 3, 10, "">}> {
          talos.sv.symbol.instance_body @s7.bus <{hierarchical_name = "top.u", name = "bus", node_id = 7 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">, source_end_column = 38 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "bus", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.u, vpi_scope_kind = 601 : i32} {
            talos.sv.symbol.variable @s8.a <{hierarchical_name = "top.u.a", lifetime = 1 : i32, name = "a", node_id = 8 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 20, "c5.sv", 1, 21, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 20, "c5.sv", 1, 21, "">}> {
            }
            talos.sv.symbol.variable @s9.b <{hierarchical_name = "top.u.b", lifetime = 1 : i32, name = "b", node_id = 9 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 23, "c5.sv", 1, 24, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 24 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 23, "c5.sv", 1, 24, "">}> {
            }
          }
        }
        talos.sv.symbol.variable @s10.h <{hierarchical_name = "top.h", lifetime = 1 : i32, name = "h", node_id = 10 : i64, original_source_range = !talos.source_range<"c5.sv", 4, 15, "c5.sv", 4, 16, "">, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.u, "">, source_end_column = 16 : i64, source_end_line = 4 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 4, 15, "c5.sv", 4, 16, "">}> {
        }
        talos.sv.symbol.subroutine @s11.f <{hierarchical_name = "top.f", name = "f", node_id = 11 : i64, original_source_range = !talos.source_range<"c5.sv", 5, 3, "c5.sv", 8, 14, "">, return_variable_path = "top.f.f", return_variable_symbol = @s2.$root::@s4.top::@s5.top::@s11.f::@s13.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, source_end_column = 14 : i64, source_end_line = 8 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 5, 3, "c5.sv", 8, 14, "">, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 12 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 7, 21, "">, source_end_column = 21 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 7, 21, "">}> {
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 13 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 21, "">, source_end_column = 21 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 21, "">}> {
              talos.sv.statement.expression_statement <{node_id = 14 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 21, "">, source_end_column = 21 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 21, "">}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 20, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 20, "">}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 16 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 13, "">, referenced_path = "top.bus.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.bus::@s18.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 13, "">}> attributes {is_signed = false, member_name = "b"} {
                    talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 11, "">, referenced_path = "top.h", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.h, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.u, "">, source_end_column = 11 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 10, "c5.sv", 6, 11, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.unary_op <{node_id = 18 : i64, operator_kind = 2 : i32, original_source_range = !talos.source_range<"c5.sv", 6, 16, "c5.sv", 6, 20, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 16, "c5.sv", 6, 20, "">}> attributes {is_signed = false} {
                    talos.sv.expression.member_access <{node_id = 19 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 17, "c5.sv", 6, 20, "">, referenced_path = "top.bus.b", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.bus::@s18.b, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 17, "c5.sv", 6, 20, "">}> attributes {is_signed = false, member_name = "b"} {
                      talos.sv.expression.named_value <{node_id = 20 : i64, original_source_range = !talos.source_range<"c5.sv", 6, 17, "c5.sv", 6, 18, "">, referenced_path = "top.h", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.h, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.u, "">, source_end_column = 18 : i64, source_end_line = 6 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 6, 17, "c5.sv", 6, 18, "">}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 21 : i64, original_source_range = !talos.source_range<"c5.sv", 7, 5, "c5.sv", 7, 21, "">, source_end_column = 21 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 7, 5, "c5.sv", 7, 21, "">}> {
              talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 20 : i32, original_source_range = !talos.source_range<"c5.sv", 7, 12, "c5.sv", 7, 20, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 7, 12, "c5.sv", 7, 20, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 23 : i64, original_source_range = !talos.source_range<"c5.sv", 7, 12, "c5.sv", 7, 13, "">, referenced_path = "top.f.y", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.f::@s12.y, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 7, 12, "c5.sv", 7, 13, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.member_access <{node_id = 24 : i64, original_source_range = !talos.source_range<"c5.sv", 7, 17, "c5.sv", 7, 20, "">, referenced_path = "top.bus.a", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s16.bus::@s17.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 7, 17, "c5.sv", 7, 20, "">}> attributes {is_signed = false, member_name = "a"} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"c5.sv", 7, 17, "c5.sv", 7, 18, "">, referenced_path = "top.h", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s10.h, semantic_type = !talos.virtual_interface<@s2.$root::@s5.top::@s6.u, "">, source_end_column = 18 : i64, source_end_line = 7 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 7, 17, "c5.sv", 7, 18, "">}> attributes {is_signed = false} {
                  }
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s12.y <{direction = 0 : i32, hierarchical_name = "top.f.y", name = "y", node_id = 26 : i64, original_source_range = !talos.source_range<"c5.sv", 5, 32, "c5.sv", 5, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 5 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 5, 32, "c5.sv", 5, 33, "">}> {
          }
          talos.sv.symbol.variable @s13.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 27 : i64, original_source_range = !talos.source_range<"c5.sv", 5, 26, "c5.sv", 5, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 5 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 5, 26, "c5.sv", 5, 26, "">}> {
          }
        }
        talos.sv.symbol.variable @s14.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 28 : i64, original_source_range = !talos.source_range<"c5.sv", 9, 7, "c5.sv", 9, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 9 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 9, 7, "c5.sv", 9, 8, "">}> {
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 29 : i64, original_source_range = !talos.source_range<"c5.sv", 10, 3, "c5.sv", 10, 23, "">, procedure_kind = 0 : i32, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 10, 3, "c5.sv", 10, 23, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 30 : i64, original_source_range = !talos.source_range<"c5.sv", 10, 11, "c5.sv", 10, 23, "">, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 10, 11, "c5.sv", 10, 23, "">}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 31 : i64, original_source_range = !talos.source_range<"c5.sv", 10, 17, "c5.sv", 10, 21, "">, referenced_path = "top.f", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s11.f, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 10 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 10, 17, "c5.sv", 10, 21, "">, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 32 : i64, original_source_range = !talos.source_range<"c5.sv", 10, 19, "c5.sv", 10, 20, "">, referenced_path = "top.g", referenced_symbol = @s2.$root::@s4.top::@s5.top::@s14.g, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 10 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 10, 19, "c5.sv", 10, 20, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 33 : i64, original_source_range = !talos.source_range<"c5.sv", 10, 22, "c5.sv", 10, 23, "">, source_end_column = 23 : i64, source_end_line = 10 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 10, 22, "c5.sv", 10, 23, "">}> {
            }
          }
        }
        talos.sv.symbol.instance_body @s16.bus <{hierarchical_name = "top.bus", name = "bus", node_id = 34 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">, source_end_column = 38 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 1, "c5.sv", 1, 38, "">}> attributes {is_virtual_interface_type_instance = true, simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "bus", simulation.vpi_top = false, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, virtual_interface_identity = @s2.$root::@s5.top::@s6.u, vpi_scope_kind = 601 : i32} {
          talos.sv.symbol.variable @s17.a <{hierarchical_name = "top.bus.a", lifetime = 1 : i32, name = "a", node_id = 35 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 20, "c5.sv", 1, 21, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 20, "c5.sv", 1, 21, "">}> {
          }
          talos.sv.symbol.variable @s18.b <{hierarchical_name = "top.bus.b", lifetime = 1 : i32, name = "b", node_id = 36 : i64, original_source_range = !talos.source_range<"c5.sv", 1, 23, "c5.sv", 1, 24, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 24 : i64, source_end_line = 1 : i64, source_file = "c5.sv", source_range = !talos.source_range<"c5.sv", 1, 23, "c5.sv", 1, 24, "">}> {
          }
        }
      }
    }
  }
}

