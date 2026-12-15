// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A strobed or continuous display is no subprocess of the thread that asks
// for it (IEEE 1800-2023 9.6, 21.2.2, 21.2.3, 24.3). Its callback process is
// detached: wait fork does not wait for it, and neither a disable nor the end
// of its program cancels it.
//
//   module top;
//     bit a;
//     initial begin $strobe("%b", a); $monitor("%b", a); wait fork; end
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.fork.10.0.0(
// CHECK-SAME: attributes {schedule.detached_controls
// CHECK-LABEL: simulation.func private @unit_0.fork.14.1.1(
// CHECK-SAME: attributes {schedule.detached_controls
// CHECK-SAME: simulation.persistent_monitor

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.spawn @unit_0.fork.10.0.0(
// CHECK-SAME: simulation.postponed_display
// CHECK: simulation.spawn @unit_0.fork.14.1.1(
// CHECK-NEXT: simulation.monitor.register
// CHECK-NEXT: simulation.suspend.children

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 4, 10, "">, source_end_column = 10 : i64, source_end_line = 4 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 4, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 5, 1, "">, source_end_column = 1 : i64, source_end_line = 5 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 5, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"tc.sv", 1, 8, "tc.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 1, 8, "tc.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 4, 10, "">, source_end_column = 10 : i64, source_end_line = 4 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 1, 1, "tc.sv", 4, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, original_source_range = !talos.source_range<"tc.sv", 2, 7, "tc.sv", 2, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 2 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 2, 7, "tc.sv", 2, 8, "">}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 3, "tc.sv", 3, 68, "">, procedure_kind = 0 : i32, source_end_column = 68 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 3, "tc.sv", 3, 68, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 11, "tc.sv", 3, 68, "">, source_end_column = 68 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 11, "tc.sv", 3, 68, "">}> {
            talos.sv.statement.list <{node_id = 8 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 11, "tc.sv", 3, 68, "">, source_end_column = 68 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 11, "tc.sv", 3, 68, "">}> {
              talos.sv.statement.expression_statement <{node_id = 9 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 17, "tc.sv", 3, 34, "">, source_end_column = 34 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 17, "tc.sv", 3, 34, "">}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 17, "tc.sv", 3, 33, "">, semantic_type = !talos.void, source_end_column = 33 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 17, "tc.sv", 3, 33, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "%b", node_id = 11 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 25, "tc.sv", 3, 29, "">, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 29 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 25, "tc.sv", 3, 29, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 12 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 31, "tc.sv", 3, 32, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 32 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 31, "tc.sv", 3, 32, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 13 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 35, "tc.sv", 3, 53, "">, source_end_column = 53 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 35, "tc.sv", 3, 53, "">}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$monitor", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 35, "tc.sv", 3, 52, "">, semantic_type = !talos.void, source_end_column = 52 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 35, "tc.sv", 3, 52, "">, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "%b", node_id = 15 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 44, "tc.sv", 3, 48, "">, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 48 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 44, "tc.sv", 3, 48, "">}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.named_value <{node_id = 16 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 50, "tc.sv", 3, 51, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 51 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 50, "tc.sv", 3, 51, "">}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.wait_fork <{node_id = 17 : i64, original_source_range = !talos.source_range<"tc.sv", 3, 54, "tc.sv", 3, 64, "">, source_end_column = 64 : i64, source_end_line = 3 : i64, source_file = "tc.sv", source_range = !talos.source_range<"tc.sv", 3, 54, "tc.sv", 3, 64, "">}> {
              }
            }
          }
        }
      }
    }
  }
}

