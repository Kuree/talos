// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 --split-input-file | FileCheck %s

//   function static int f(input bit a, output int b);
//     if (a) b = 1;
//     return a;
//   endfunction
//   function automatic int g(); int y; void'(f(1, y)); return y; endfunction
//   initial begin r = f.a; $strobe("%0d", g()); end
// Because f.a is named, b is a variable of the design, too. The $strobe, which
// must not write, has private ones of both (IEEE 1800-2023 4.4.2.9, 13.4.2).

// CHECK-LABEL: simulation.func private @unit_0.__private(
// CHECK-SAME: %[[A:[^ :]+]]: !simulation.ref<i1>
// CHECK-SAME: %[[B:[^ :]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[A]]
// CHECK: simulation.ref.store %{{.+}} to %[[B]]
// CHECK: simulation.return %{{.+}}, %{{.+}} : i32, i32
// CHECK-LABEL: simulation.func private @unit_1.__private(
// CHECK: simulation.call @unit_0.__private(
// CHECK-LABEL: simulation.func private @unit_2.fork
// CHECK: simulation.ref.alloc
// CHECK: simulation.ref.alloc
// CHECK: simulation.call @unit_1.__private(

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s6.f <{default_lifetime = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 6 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s9.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 8 : i64}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.f.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s8.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 14 : i64}> {
              talos.sv.expression.conversion <{node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_implicit = true, is_signed = true} {
                talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s7.a <{direction = 0 : i32, hierarchical_name = "top.f.a", lifetime = 1 : i32, name = "a", node_id = 18 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          talos.sv.symbol.formal_argument @s8.b <{direction = 1 : i32, hierarchical_name = "top.f.b", lifetime = 1 : i32, name = "b", node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s9.f <{hierarchical_name = "top.f.f", is_compiler_generated, lifetime = 1 : i32, name = "f", node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s10.g <{hierarchical_name = "top.g", name = "g", node_id = 21 : i64, return_variable_path = "top.g.g", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10.g::@s11.g, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 23 : i64, referenced_path = "top.g.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g::@s12.y}> {}
            talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, is_void_casted, node_id = 25 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1", is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.g.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g::@s12.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.empty_argument <{node_id = 30 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 31 : i64}> {
              talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.g.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g::@s12.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.variable @s11.g <{hierarchical_name = "top.g.g", is_compiler_generated, name = "g", node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s12.y <{hierarchical_name = "top.g.y", name = "y", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 35 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 36 : i64}> {
            talos.sv.statement.list <{node_id = 37 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.r, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.conversion <{node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_implicit = true, is_signed = true} {
                    talos.sv.expression.conversion <{node_id = 42 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true} {
                      talos.sv.expression.hierarchical_value <{node_id = 43 : i64, referenced_path = "top.f.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.f::@s7.a, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 44 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 45 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 46 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 47 : i64, referenced_path = "top.g", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.g, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// -----

// The output of a static function that some path does not write is a variable of
// the design. In $strobe, the function runs on a private copy of it
// (IEEE 1800-2023 4.4.2.9, 6.21, 13.4.2, 13.5).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[OUT:.+]] = simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[OUT]]
// CHECK: %[[OLD:.+]] = simulation.ref.load %[[OUT]]
// CHECK: simulation.return %[[OLD]]
// CHECK-LABEL: simulation.func private @unit_1.__private(
// CHECK-SAME: %[[OUTPRIV:[^ :]+]]: !simulation.ref<i32>
// CHECK-NOT: simulation.context.storage
// CHECK: simulation.ref.store %{{.+}} to %[[OUTPRIV]]
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @unit_3.fork
// CHECK: simulation.context.storage
// CHECK: simulation.ref.alloc
// CHECK: simulation.call @unit_2.__private(

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s10.out <{hierarchical_name = "top.out", lifetime = 1 : i32, name = "out", node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.subroutine @s5.ordinary_only <{default_lifetime = 1 : i32, hierarchical_name = "top.ordinary_only", name = "ordinary_only", node_id = 5 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 7 : i64}> {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.ordinary_only.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.ordinary_only::@s6a.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.ordinary_only.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.ordinary_only::@s6.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "23", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s6a.c <{direction = 0 : i32, hierarchical_name = "top.ordinary_only.c", lifetime = 1 : i32, name = "c", node_id = 13 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          talos.sv.symbol.formal_argument @s6.y <{direction = 1 : i32, hierarchical_name = "top.ordinary_only.y", lifetime = 1 : i32, name = "y", node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s7.postponed_callee <{default_lifetime = 1 : i32, hierarchical_name = "top.postponed_callee", name = "postponed_callee", node_id = 15 : i64, return_variable_path = "top.postponed_callee.postponed_callee", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s7.postponed_callee::@s9r.postponed_callee, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>, !talos.integral<32, true, false, 31 : 0, int>) -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 16 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 17 : i64}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.postponed_callee.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.postponed_callee::@s8.c, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
              talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.postponed_callee.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.postponed_callee::@s9.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "23", is_declared_unsized = true, node_id = 24 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.statement.return <{node_id = 25 : i64}> {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.postponed_callee.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.postponed_callee::@s9.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s8.c <{direction = 0 : i32, hierarchical_name = "top.postponed_callee.c", lifetime = 1 : i32, name = "c", node_id = 27 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
          talos.sv.symbol.formal_argument @s9.y <{direction = 1 : i32, hierarchical_name = "top.postponed_callee.y", lifetime = 1 : i32, name = "y", node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s9r.postponed_callee <{hierarchical_name = "top.postponed_callee.postponed_callee", is_compiler_generated, lifetime = 1 : i32, name = "postponed_callee", node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.subroutine @s10g.helper <{hierarchical_name = "top.helper", name = "helper", node_id = 30 : i64, return_variable_path = "top.helper.helper", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s10g.helper::@s10r.helper, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 32 : i64, referenced_path = "top.helper.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10g.helper::@s10v.v}> {}
            talos.sv.statement.return <{node_id = 33 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "postponed_callee", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 34 : i64, referenced_path = "top.postponed_callee", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.postponed_callee, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {
                talos.sv.expression.conversion <{node_id = 35 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1", is_implicit = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 37 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.helper.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10g.helper::@s10v.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.empty_argument <{node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
          }
          talos.sv.symbol.variable @s10r.helper <{hierarchical_name = "top.helper.helper", is_compiler_generated, name = "helper", node_id = 40 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.variable @s10v.v <{hierarchical_name = "top.helper.v", name = "v", node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 42 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 43 : i64}> {
            talos.sv.statement.list <{node_id = 44 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 45 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "ordinary_only", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = true, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 46 : i64, referenced_path = "top.ordinary_only", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.ordinary_only, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                  talos.sv.expression.conversion <{node_id = 47 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {folded_constant = "1'b1", is_implicit = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.out", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.out, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    talos.sv.expression.empty_argument <{node_id = 51 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$strobe", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 53 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.string_literal <{constant_value = "%0d", node_id = 54 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "helper", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 55 : i64, referenced_path = "top.helper", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10g.helper, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
