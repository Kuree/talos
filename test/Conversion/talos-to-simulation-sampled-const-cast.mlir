// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The sampled value of a const cast is the current value of its operand (IEEE
// 1800-2023 16.5.1), in $sampled and in the property of an assertion.
//
//   always @(c) x = $sampled(a + const'(b));
//   assert property (@(posedge c) const'(a) == b);

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[A:.+]] = simulation.assert.sampled_read %arg0 from %arg2
// CHECK-NEXT: %[[B:.+]] = simulation.ref.load %arg3
// CHECK-NEXT: %[[LHS:.+]] = simulation.packed.flatten %[[A]]
// CHECK-NEXT: %[[RHS:.+]] = simulation.packed.flatten %[[B]]
// CHECK-NEXT: arith.addi %[[LHS]], %[[RHS]]
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[A:.+]] = simulation.ref.load %arg2
// CHECK-NEXT: %[[B:.+]] = simulation.assert.sampled_read %arg0 from %arg3
// CHECK-NEXT: %[[LHS:.+]] = simulation.packed.flatten %[[A]]
// CHECK-NEXT: %[[RHS:.+]] = simulation.packed.flatten %[[B]]
// CHECK-NEXT: arith.cmpi ne, %[[LHS]], %[[RHS]]

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 6, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 7, 1, "">, source_end_column = 1 : i64, source_end_line = 7 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 7, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"test.sv", 1, 8, "test.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 1, 8, "test.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 1, 1, "test.sv", 6, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 5 : i64, original_source_range = !talos.source_range<"test.sv", 2, 7, "test.sv", 2, 8, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 8 : i64, source_end_line = 2 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 2, 7, "test.sv", 2, 8, "">}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, original_source_range = !talos.source_range<"test.sv", 3, 13, "test.sv", 3, 14, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 14 : i64, source_end_line = 3 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 3, 13, "test.sv", 3, 14, "">}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, original_source_range = !talos.source_range<"test.sv", 3, 16, "test.sv", 3, 17, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 17 : i64, source_end_line = 3 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 3, 16, "test.sv", 3, 17, "">}> {
        }
        talos.sv.symbol.variable @s8.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 8 : i64, original_source_range = !talos.source_range<"test.sv", 3, 19, "test.sv", 3, 20, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 20 : i64, source_end_line = 3 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 3, 19, "test.sv", 3, 20, "">}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, original_source_range = !talos.source_range<"test.sv", 4, 3, "test.sv", 4, 43, "">, procedure_kind = 2 : i32, source_end_column = 43 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 3, "test.sv", 4, 43, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 10 : i64, original_source_range = !talos.source_range<"test.sv", 4, 10, "test.sv", 4, 43, "">, source_end_column = 43 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 10, "test.sv", 4, 43, "">}> {
            talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 11 : i64, original_source_range = !talos.source_range<"test.sv", 4, 12, "test.sv", 4, 13, "">, source_end_column = 13 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 12, "test.sv", 4, 13, "">}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, original_source_range = !talos.source_range<"test.sv", 4, 12, "test.sv", 4, 13, "">, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 13 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 12, "test.sv", 4, 13, "">}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.expression_statement <{node_id = 13 : i64, original_source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 43, "">, source_end_column = 43 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 43, "">}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, original_source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 42, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 42 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 42, "">}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 15 : i64, original_source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 16, "">, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.x, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 16 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 15, "test.sv", 4, 16, "">}> attributes {is_signed = false} {
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$sampled", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, original_source_range = !talos.source_range<"test.sv", 4, 19, "test.sv", 4, 42, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 42 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 19, "test.sv", 4, 42, "">, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 0 : i32, original_source_range = !talos.source_range<"test.sv", 4, 28, "test.sv", 4, 41, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 41 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 28, "test.sv", 4, 41, "">}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 18 : i64, original_source_range = !talos.source_range<"test.sv", 4, 28, "test.sv", 4, 29, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 29 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 28, "test.sv", 4, 29, "">}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.conversion <{node_id = 19 : i64, original_source_range = !talos.source_range<"test.sv", 4, 32, "test.sv", 4, 41, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 41 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 32, "test.sv", 4, 41, "">}> attributes {is_const_cast = true, is_implicit = false, is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 20 : i64, original_source_range = !talos.source_range<"test.sv", 4, 39, "test.sv", 4, 40, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 40 : i64, source_end_line = 4 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 4, 39, "test.sv", 4, 40, "">}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 21 : i64, original_source_range = !talos.source_range<"test.sv", 5, 3, "test.sv", 5, 49, "">, procedure_kind = 2 : i32, source_end_column = 49 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 3, "test.sv", 5, 49, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 22 : i64, original_source_range = !talos.source_range<"test.sv", 5, 3, "test.sv", 5, 49, "">, source_end_column = 49 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 3, "test.sv", 5, 49, "">}> attributes {simulation.vpi_assertion_clock = 24 : i64, simulation.vpi_assertion_clock_origin = false} {
            talos.sv.assertion.clocking <{node_id = 23 : i64, original_source_range = !talos.source_range<"test.sv", 5, 20, "test.sv", 5, 47, "">, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 20, "test.sv", 5, 47, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 24 : i64, original_source_range = !talos.source_range<"test.sv", 5, 22, "test.sv", 5, 31, "">, source_end_column = 31 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 22, "test.sv", 5, 31, "">}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, original_source_range = !talos.source_range<"test.sv", 5, 30, "test.sv", 5, 31, "">, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 31 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 30, "test.sv", 5, 31, "">}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 26 : i64, original_source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 47, "">, repetition_is_unbounded = false, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 47, "">}> {
                talos.sv.expression.binary_op <{node_id = 27 : i64, operator_kind = 9 : i32, original_source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 47, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 47, "">}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 28 : i64, original_source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 42, "">, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 42 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 33, "test.sv", 5, 42, "">}> attributes {is_const_cast = true, is_implicit = false, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 29 : i64, original_source_range = !talos.source_range<"test.sv", 5, 40, "test.sv", 5, 41, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 41 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 40, "test.sv", 5, 41, "">}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 30 : i64, original_source_range = !talos.source_range<"test.sv", 5, 46, "test.sv", 5, 47, "">, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 47 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 46, "test.sv", 5, 47, "">}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 31 : i64, original_source_range = !talos.source_range<"test.sv", 5, 48, "test.sv", 5, 49, "">, source_end_column = 49 : i64, source_end_line = 5 : i64, source_file = "test.sv", source_range = !talos.source_range<"test.sv", 5, 48, "test.sv", 5, 49, "">}> {
            }
          }
        }
      }
    }
  }
}

