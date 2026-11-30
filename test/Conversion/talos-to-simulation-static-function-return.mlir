// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 13.4.2: the declarations of a static function -- including
// the implicit variable that holds its return value -- are static, so the
// return variable keeps design storage and its value persists between calls.

module {
  talos.sv.symbol.definition @s0.static_function_return <{definition_kind = 0 : i32, hierarchical_name = "static_function_return", name = "static_function_return", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.static_function_return <{hierarchical_name = "static_function_return", is_uninstantiated = false, name = "static_function_return", node_id = 3 : i64, referenced_path = "static_function_return", referenced_symbol = @s0.static_function_return}> {
      talos.sv.symbol.instance_body @s4.static_function_return <{hierarchical_name = "static_function_return", name = "static_function_return", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.subroutine @s5.accumulate <{default_lifetime = 1 : i32, hierarchical_name = "static_function_return.accumulate", name = "accumulate", node_id = 5 : i64, return_variable_path = "static_function_return.accumulate.accumulate", return_variable_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate::@s7.accumulate, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 6 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "static_function_return.accumulate.accumulate", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate::@s7.accumulate, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.binary_op <{node_id = 9 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "static_function_return.accumulate.accumulate", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate::@s7.accumulate, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "static_function_return.accumulate.step", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate::@s6.step, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.step <{direction = 0 : i32, hierarchical_name = "static_function_return.accumulate.step", lifetime = 1 : i32, name = "step", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.variable @s7.accumulate <{hierarchical_name = "static_function_return.accumulate.accumulate", is_compiler_generated, name = "accumulate", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.variable @s8.value <{hierarchical_name = "static_function_return.value", lifetime = 1 : i32, name = "value", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "static_function_return", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "static_function_return.value", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s8.value, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "accumulate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 19 : i64, referenced_path = "static_function_return.accumulate", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 21 : i64}> {
            talos.sv.expression.binary_op <{node_id = 22 : i64, operator_kind = 10 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1", is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "accumulate", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 23 : i64, referenced_path = "static_function_return.accumulate", referenced_symbol = @s1.$root::@s3.static_function_return::@s4.static_function_return::@s5.accumulate, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {folded_constant = "32'd1", is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.empty <{node_id = 26 : i64}> {
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.storage.decl {{[0-9]+}} {{.*}} hierarchy "static_function_return.accumulate.accumulate"
// CHECK-COUNT-2: simulation.call
// CHECK-NOT: talos.sv.
