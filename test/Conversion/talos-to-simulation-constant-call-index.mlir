// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

//   function automatic int shown(int n); $display; return n; endfunction
//   function int value(int n); if (n) value = n; else value = 0; endfunction
//   bit [7:0] a, b;
//   bit x;
//   always_comb b[shown(3)] = b[shown(0)];
//   initial begin
//     x = a[value(1)];
//     a[shown(2)] = 1;
//   end
// A constant index calls a function that prints each time the select is
// evaluated, but one that only returns a value never. The elaborated value
// addresses the fixed bit and the select stays a static prefix, so the
// always_comb waits for b[0] alone (IEEE 1800-2023 9.2.2.2.1, 11.5.3, 13.4.3).

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.display
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[SRC:.+]] = simulation.ref.subelement %arg1{{\[\[7\]\]}}
// CHECK: %[[VALUE:.+]] = simulation.ref.load %[[SRC]]
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.array.extract_dynamic
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.ref.array_element
// CHECK: %[[TARGET:.+]] = simulation.ref.subelement %arg1{{\[\[4\]\]}}
// CHECK: simulation.ref.store %[[VALUE]] to %[[TARGET]]
// CHECK-NOT: simulation.call
// CHECK: %[[READ:.+]] = simulation.ref.extract %arg1 from 0
// CHECK-NEXT: simulation.suspend.change %[[READ]]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.call
// CHECK: simulation.ref.subelement %arg1{{\[\[6\]\]}}
// CHECK: simulation.ref.store
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.ref.array_element
// CHECK: simulation.ref.subelement %arg1{{\[\[5\]\]}}
// CHECK-NOT: simulation.call

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.shown <{hierarchical_name = "top.shown", name = "shown", node_id = 5 : i64, return_variable_path = "top.shown.shown", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown::@s7.shown, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.shown", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown}> attributes {is_signed = false} {}
            }
            talos.sv.statement.return <{node_id = 9 : i64}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.shown.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown::@s6.n, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s6.n <{direction = 0 : i32, hierarchical_name = "top.shown.n", name = "n", node_id = 11 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s7.shown <{hierarchical_name = "top.shown.shown", is_compiler_generated, name = "shown", node_id = 12 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.subroutine @s8.value <{default_lifetime = 1 : i32, hierarchical_name = "top.value", name = "value", node_id = 13 : i64, return_variable_path = "top.value.value", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.value::@s10.value, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 14 : i64}> {
            talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.value.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.value::@s9.n, semantic_type = !int}> attributes {is_signed = true} {}
            talos.sv.statement.expression_statement <{node_id = 100 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 101 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 102 : i64, referenced_path = "top.value.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.value::@s10.value, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.value.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.value::@s9.n, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 104 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 105 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.value.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.value::@s10.value, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 107 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s9.n <{direction = 0 : i32, hierarchical_name = "top.value.n", lifetime = 1 : i32, name = "n", node_id = 16 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s10.value <{hierarchical_name = "top.value.value", is_compiler_generated, lifetime = 1 : i32, name = "value", node_id = 17 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @s11.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
        talos.sv.symbol.variable @s12.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {}
        talos.sv.symbol.variable @s13.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 20 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 21 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shown", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 26 : i64, referenced_path = "top.shown", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "3", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 27 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
              talos.sv.expression.element_select <{node_id = 28 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.b, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shown", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 30 : i64, referenced_path = "top.shown", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 31 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 32 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 33 : i64}> {
            talos.sv.statement.list <{node_id = 34 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.x, semantic_type = !bit}> attributes {is_signed = false} {}
                  talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "value", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 40 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.value, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 41 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 42 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 43 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.a, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> attributes {is_signed = false} {}
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "shown", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 46 : i64, referenced_path = "top.shown", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.shown, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "2", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 47 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 48 : i64, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 49 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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

