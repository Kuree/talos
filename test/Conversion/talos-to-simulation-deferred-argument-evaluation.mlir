// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.4: what the action of a deferred assertion passes by
// value, function calls included, is evaluated when the assertion expression
// is. The process calls the function and the report receives its result.
//
// module top;
//   int value = 7;
//   function int twice(input int x);
//     return x + value;
//   endfunction
//   initial begin
//     assert #0 (0) else $display("%0d", twice(value));
//     value = 9;
//   end
// endmodule

// CHECK-LABEL: simulation.func private @unit_2.fork.17.0.1.fork.17.0.1(
// CHECK-SAME: %[[RESULT:[^:, ]*]]: i32
// CHECK-NOT: simulation.call
// CHECK: simulation.display {{.*}}, %[[RESULT]])
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[VALUE:.*]] = simulation.ref.load %arg1
// CHECK: %[[TWICE:.*]] = simulation.call @unit_1(%arg0, %[[VALUE]])
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn @unit_2.fork.17.0.1(%arg0, %[[TWICE]],
// CHECK: simulation.ref.store %c9_i32{{.*}} to %arg1

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "top.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.subroutine @s6.twice <{default_lifetime = 1 : i32, hierarchical_name = "top.twice", name = "twice", node_id = 7 : i64, return_variable_path = "top.twice.twice", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.twice::@s8.twice, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 8 : i64}> {
            talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.twice.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.twice::@s7.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.x <{direction = 0 : i32, hierarchical_name = "top.twice.x", lifetime = 1 : i32, name = "x", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.variable @s8.twice <{hierarchical_name = "top.twice.twice", is_compiler_generated, lifetime = 1 : i32, name = "twice", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 15 : i64}> {
            talos.sv.statement.list <{node_id = 16 : i64}> {
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = true, is_final = false, node_id = 17 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                  talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                    talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "twice", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 22 : i64, referenced_path = "top.twice", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.twice, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "9", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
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

