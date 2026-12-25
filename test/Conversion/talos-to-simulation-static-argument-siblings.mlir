// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// function int f(input int n, output int y); y = n + 1; return n; endfunction
// initial r = f(1, s);
// initial #1 f.n = 2;
// All calls of a static function share its arguments (IEEE 1800-2023 13.4.2).
// Other code names only n, but y is its static variable too, so that a call in
// the function would change both.

// CHECK-DAG: simulation.storage.decl [[N:[0-9]+]] {{.*}} hierarchy "top.f.n"
// CHECK-DAG: simulation.storage.decl [[Y:[0-9]+]] {{.*}} hierarchy "top.f.y"

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[VN:.+]] = simulation.context.storage %{{.+}}{{\[}}[[N]]]
// CHECK-NEXT: simulation.ref.store %c1_i32 to %[[VN]]
// CHECK: %[[VY:.+]] = simulation.context.storage %{{.+}}{{\[}}[[Y]]]
// CHECK: %[[LN:.+]] = simulation.ref.load %[[VN]]
// CHECK: %[[SUM:.+]] = arith.addi %[[LN]]
// CHECK: simulation.ref.store %[[SUM]] to %[[VY]]
// CHECK: %[[LY:.+]] = simulation.ref.load %[[VY]]
// CHECK: simulation.return %{{.+}}, %[[LY]] : i32, i32

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.variable @s6.s <{hierarchical_name = "top.s", lifetime = 1 : i32, name = "s", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s7.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 7 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s10.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 8 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.f.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s9.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 15 : i64}> {
              talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s8.n <{direction = 0 : i32, hierarchical_name = "top.f.n", lifetime = 1 : i32, name = "n", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.formal_argument @s9.y <{direction = 1 : i32, hierarchical_name = "top.f.y", lifetime = 1 : i32, name = "y", node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s10.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 20 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 21 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.s, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.empty_argument <{node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 29 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 30 : i64}> {
            talos.sv.timing.delay <{node_id = 31 : i64}> {
              talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
            talos.sv.statement.expression_statement <{node_id = 33 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.hierarchical_value <{node_id = 35 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.f::@s8.n, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
        }
      }
    }
  }
}
