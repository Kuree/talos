// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-DAG: %[[HIGH:.*]] = arith.constant 100 : i32
// CHECK-DAG: %[[LOW:.*]] = arith.constant 0 : i32
// CHECK: %[[SEED_LOGIC:.*]] = simulation.ref.load
// CHECK: %[[SEED_BITS:.*]] = simulation.logic.to_bits %[[SEED_LOGIC]]
// CHECK-NOT: simulation.random.seed
// CHECK: %[[RESULT:.*]], %[[NEXT_SEED:.*]] = simulation.random.distribution {{.*}}, %[[SEED_BITS]], %[[LOW]], %[[HIGH]] <{distribution = #simulation.random_distribution<uniform>}>
// CHECK: %[[UPDATED:.*]] = simulation.logic.from_bits %[[NEXT_SEED]]
// CHECK: simulation.ref.store %[[UPDATED]]
// CHECK: simulation.display {{.*}}({{.*}}, %[[RESULT]])

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.statement_block @s5 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 5 : i64}> {
          talos.sv.symbol.variable @s6.seed <{hierarchical_name = "top.seed", lifetime = 1 : i32, name = "seed", node_id = 6 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
            talos.sv.expression.conversion <{node_id = 7 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
              talos.sv.expression.integer_literal <{constant_value = "1234", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 10 : i64}> {
            talos.sv.statement.list <{node_id = 11 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 12 : i64, referenced_path = "top.seed", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5::@s6.seed}> {
              }
              talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s5}> {
                  talos.sv.expression.string_literal <{constant_value = "%d", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                  }
                  talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$dist_uniform", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s5}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.seed", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5::@s6.seed, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                      talos.sv.expression.empty_argument <{node_id = 19 : i64, semantic_type = !talos.integral<32, true, true, 31 : 0, integer>}> {
                      }
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "100", node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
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
