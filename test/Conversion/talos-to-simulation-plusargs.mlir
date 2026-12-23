// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// $test$plusargs matches whatever text it is handed; $value$plusargs splits
// its literal format so the runtime matches the name and the conversion is
// picked here. A miss leaves the destination alone, so only a match stores.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.plusarg.test
// CHECK: %[[PREFIX:.*]] = simulation.string.literal "SEED="
// CHECK: %[[TAIL:.*]], %[[FOUND:.*]] = simulation.plusarg.value {{.*}}, %[[PREFIX]]
// CHECK: %[[PARSED:.*]] = simulation.plusarg.parse_logic %[[TAIL]] <{radix = #simulation.radix<decimal>}> : (!simulation.string) -> !simulation.logic<32>
// CHECK: %[[MATCHED:.*]] = arith.cmpi ne, %[[FOUND]]
// CHECK-NEXT: cf.cond_br %[[MATCHED]], ^[[STORE:.*]], ^[[RESUME:[^ ]*]]
// CHECK: ^[[STORE]]:
// CHECK-NEXT: simulation.ref.store %[[PARSED]] to
// CHECK-NEXT: cf.br ^[[RESUME]]

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.value <{hierarchical_name = "top.value", lifetime = 1 : i32, name = "value", node_id = 5 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
        }
        talos.sv.symbol.variable @s6.name <{hierarchical_name = "top.name", lifetime = 1 : i32, name = "name", node_id = 6 : i64, semantic_type = !talos.string}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 8 : i64}> {
            talos.sv.statement.list <{node_id = 9 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.string}> {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.name", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.name, semantic_type = !talos.string}> {
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "TRACE", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<39 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    }
                  }
                }
              }
              talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 15 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$test$plusargs", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.name", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.name, semantic_type = !talos.string}> {
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 18 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 19 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    }
                    talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 23 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$value$plusargs", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.string_literal <{constant_value = "SEED=%d", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<55 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    }
                    talos.sv.expression.empty_argument <{node_id = 28 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 29 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                    }
                    talos.sv.expression.binary_op <{node_id = 32 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.value, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                      talos.sv.expression.conversion <{node_id = 34 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", node_id = 35 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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
    }
  }
}
