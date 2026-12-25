// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// function int f(input int a, input int b); return a + b; endfunction
// function void g(input int c); fork r = c; join_none endfunction
// initial begin r = f(1, 2) + f.b; g(5); end
// The arguments of a static function are static variables. A call writes them if
// code outside of the function or a process that it forks can read one of them
// (IEEE 1800-2023 6.21, 13.4.2).

// CHECK-DAG: simulation.storage.decl [[A:[0-9]+]] {{.*}} hierarchy "top.f.a"
// CHECK-DAG: simulation.storage.decl [[B:[0-9]+]] {{.*}} hierarchy "top.f.b"
// CHECK-DAG: simulation.storage.decl [[C:[0-9]+]] {{.*}} hierarchy "top.g.c"

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[VA:.+]] = simulation.context.storage %{{.+}}{{\[}}[[A]]]
// CHECK-NEXT: simulation.ref.store %c1_i32 to %[[VA]]
// CHECK: %[[VB:.+]] = simulation.context.storage %{{.+}}{{\[}}[[B]]]
// CHECK-NEXT: simulation.ref.store %c2_i32 to %[[VB]]
// CHECK: %[[LA:.+]] = simulation.ref.load %[[VA]]
// CHECK: %[[LB:.+]] = simulation.ref.load %[[VB]]
// CHECK: arith.addi %[[LA]], %[[LB]]

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: %[[VC:.+]] = simulation.context.storage %{{.+}}{{\[}}[[C]]]
// CHECK-NEXT: simulation.ref.store %{{.+}} to %[[VC]]
// CHECK-NEXT: simulation.spawn @unit_1.fork{{[^(]*}}(%{{.+}}, %[[VC]])

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s9.f, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 7 : i64}> {
            talos.sv.expression.binary_op <{node_id = 8 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.f.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s7.a <{direction = 0 : i32, hierarchical_name = "top.f.a", lifetime = 1 : i32, name = "a", node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.formal_argument @s8.b <{direction = 0 : i32, hierarchical_name = "top.f.b", lifetime = 1 : i32, name = "b", node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s9.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s10.g <{default_lifetime = 1 : i32, hierarchical_name = "top.g", name = "g", node_id = 14 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_kind = 3 : i32, node_id = 15 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.g.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g::@s11.c, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s11.c <{direction = 0 : i32, hierarchical_name = "top.g.c", lifetime = 1 : i32, name = "c", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 22 : i64}> {
            talos.sv.statement.list <{node_id = 23 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.binary_op <{node_id = 27 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                    talos.sv.expression.hierarchical_value <{node_id = 31 : i64, referenced_path = "top.f.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 33 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
