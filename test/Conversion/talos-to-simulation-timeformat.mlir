// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Each $timeformat argument has its own default, so a call with none restores
// the IEEE defaults rather than lowering to nothing.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[SUFFIX:.*]] = simulation.bytes.constant "ns"
// CHECK-DAG: %[[EMPTY:.*]] = simulation.bytes.constant ""
// CHECK-DAG: %[[UNITS:.*]] = arith.constant -9 : i32
// CHECK-DAG: %[[DIGITS:.*]] = arith.constant 5 : i32
// CHECK-DAG: %[[WIDTH:.*]] = arith.constant 10 : i32
// CHECK-DAG: %[[ZERO:.*]] = arith.constant 0 : i32
// CHECK-DAG: %[[DEFAULT_WIDTH:.*]] = arith.constant 20 : i32
// CHECK: simulation.time.format {{.*}}, %[[UNITS]], %[[DIGITS]], %[[SUFFIX]], %[[WIDTH]]
// CHECK: simulation.time.format {{.*}}, %[[UNITS]], %[[ZERO]], %[[EMPTY]], %[[DEFAULT_WIDTH]]

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.procedural_block @s5 <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 6 : i64}> {
            talos.sv.statement.list <{node_id = 7 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
                talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$timeformat", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.unary_op <{node_id = 10 : i64, operator_kind = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    talos.sv.expression.integer_literal <{constant_value = "9", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.string}> {
                    talos.sv.expression.string_literal <{constant_value = "ns", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "10", node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$timeformat", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
