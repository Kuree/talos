// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 9.4.2: a wait condition watches the contents of a queue that
// its evaluation reads. Here only the process does that which the function
// starts with fork ... join_none (9.3.2): q is no operand, and watching it would
// start another such process for each change.
//
//   module top;
//     int q[$];
//     bit g;
//     function automatic bit f(bit s);
//       fork q.push_back(q.size()); join_none
//       return s;
//     endfunction
//     initial wait (f(g));
//   endmodule

// The condition has two captures, q and g, and watches the second.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[Q:arg[0-9]+]]: {{[^{]+}} {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %[[G:arg[0-9]+]]: {{[^,]+}}, simulation.descriptor_id = 1 : i64}
// CHECK: simulation.observer.bind @{{.+}} values(%[[Q]], %[[G]], %[[G]], %{{[0-9]+}} : {{.+}}, !simulation.managed_watch) captures 2

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 9, 10, "">, source_end_column = 10 : i64, source_end_line = 9 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 9, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 10, 1, "">, source_end_column = 1 : i64, source_end_line = 10 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 10, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"as/c6.sv", 1, 8, "as/c6.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 1, 8, "as/c6.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 9, 10, "">, source_end_column = 10 : i64, source_end_line = 9 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 1, 1, "as/c6.sv", 9, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, original_source_range = !talos.source_range<"as/c6.sv", 2, 7, "as/c6.sv", 2, 11, "">, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, source_end_column = 11 : i64, source_end_line = 2 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 2, 7, "as/c6.sv", 2, 11, "">}> {
        }
        talos.sv.symbol.variable @s6.g <{hierarchical_name = "top.g", lifetime = 1 : i32, name = "g", node_id = 6 : i64, original_source_range = !talos.source_range<"as/c6.sv", 3, 7, "as/c6.sv", 3, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 3 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 3, 7, "as/c6.sv", 3, 8, "">}> {
        }
        talos.sv.symbol.subroutine @s7.f <{hierarchical_name = "top.f", name = "f", node_id = 7 : i64, original_source_range = !talos.source_range<"as/c6.sv", 4, 3, "as/c6.sv", 7, 14, "">, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s9.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, source_end_column = 14 : i64, source_end_line = 7 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 4, 3, "as/c6.sv", 7, 14, "">, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 6, 14, "">, source_end_column = 14 : i64, source_end_line = 6 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 6, 14, "">}> {
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 9 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 32, "">, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 32, "">}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 32, "">, source_end_column = 32 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 32, "">}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "push_back", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 11 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 31, "">, semantic_type = !talos.void, source_end_column = 31 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 31, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.f", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s7.f}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 11, "">, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, source_end_column = 11 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 10, "as/c6.sv", 5, 11, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "size", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 13 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 22, "as/c6.sv", 5, 30, "">, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, source_end_column = 30 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 22, "as/c6.sv", 5, 30, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top.f", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s7.f}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 14 : i64, original_source_range = !talos.source_range<"as/c6.sv", 5, 22, "as/c6.sv", 5, 23, "">, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>, source_end_column = 23 : i64, source_end_line = 5 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 5, 22, "as/c6.sv", 5, 23, "">}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 15 : i64, original_source_range = !talos.source_range<"as/c6.sv", 6, 5, "as/c6.sv", 6, 14, "">, source_end_column = 14 : i64, source_end_line = 6 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 6, 5, "as/c6.sv", 6, 14, "">}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, original_source_range = !talos.source_range<"as/c6.sv", 6, 12, "as/c6.sv", 6, 13, "">, referenced_path = "top.f.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s8.s, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 6 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 6, 12, "as/c6.sv", 6, 13, "">}> attributes {is_signed = false} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s8.s <{direction = 0 : i32, hierarchical_name = "top.f.s", name = "s", node_id = 17 : i64, original_source_range = !talos.source_range<"as/c6.sv", 4, 32, "as/c6.sv", 4, 33, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 33 : i64, source_end_line = 4 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 4, 32, "as/c6.sv", 4, 33, "">}> {
          }
          talos.sv.symbol.variable @s9.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 18 : i64, original_source_range = !talos.source_range<"as/c6.sv", 4, 26, "as/c6.sv", 4, 26, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 26 : i64, source_end_line = 4 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 4, 26, "as/c6.sv", 4, 26, "">}> {
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 19 : i64, original_source_range = !talos.source_range<"as/c6.sv", 8, 3, "as/c6.sv", 8, 23, "">, procedure_kind = 0 : i32, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 8, 3, "as/c6.sv", 8, 23, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 20 : i64, original_source_range = !talos.source_range<"as/c6.sv", 8, 11, "as/c6.sv", 8, 23, "">, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 8, 11, "as/c6.sv", 8, 23, "">}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 21 : i64, original_source_range = !talos.source_range<"as/c6.sv", 8, 17, "as/c6.sv", 8, 21, "">, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 21 : i64, source_end_line = 8 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 8, 17, "as/c6.sv", 8, 21, "">, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 22 : i64, original_source_range = !talos.source_range<"as/c6.sv", 8, 19, "as/c6.sv", 8, 20, "">, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.g, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 20 : i64, source_end_line = 8 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 8, 19, "as/c6.sv", 8, 20, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 23 : i64, original_source_range = !talos.source_range<"as/c6.sv", 8, 22, "as/c6.sv", 8, 23, "">, source_end_column = 23 : i64, source_end_line = 8 : i64, source_file = "as/c6.sv", source_range = !talos.source_range<"as/c6.sv", 8, 22, "as/c6.sv", 8, 23, "">}> {
            }
          }
        }
      }
    }
  }
}

