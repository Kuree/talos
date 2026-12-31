// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Under --two-state, run-time index calls execute in two states and never use
// Slang's four-state elaboration fold (IEEE 1800-2023 6.3.1, 6.11.2), so
// has_x(1), has_uninit(1), and clean(1) never select stale ordinal 1 and
// always_comb watches the whole vector.

// CHECK-DAG: simulation.storage.decl [[DATA:[0-9]+]] in 1 : !simulation.packed_array<1 : 0 x i1> design hierarchy "t.data"

// always_comb with has_x(1), has_uninit(1), and clean(1): each calls its
// function at run time, never uses stale ordinal 1, and watches whole data.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[D3:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.ref.subelement {{.*}}{{\[\[1\]\]}}
// CHECK: simulation.call @unit_0(
// CHECK: simulation.array.extract_dynamic
// CHECK: simulation.suspend.change %[[D3]]

// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[D4:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.ref.subelement {{.*}}{{\[\[1\]\]}}
// CHECK: simulation.call @unit_1(
// CHECK: simulation.suspend.change %[[D4]]

// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: %[[D5:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.ref.subelement {{.*}}{{\[\[1\]\]}}
// CHECK: simulation.call @unit_2(
// CHECK: simulation.suspend.change %[[D5]]

!i = !talos.integral<32, true, false, 31 : 0, int>
!b = !talos.integral<1, false, false, 0 : 0, bit>
!l = !talos.integral<1, false, false, 0 : 0, logic>
!v = !talos.ranged_packed_array<1 : 0 x !b>
!fn = !talos.subroutine<(!i) -> !i, false>
module attributes {native.two_state} {
  talos.sv.symbol.root @r <{node_id = 1 : i64}> {
    talos.sv.symbol.instance @t <{name = "t", node_id = 2 : i64}> {
      talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
        // unit_0: has_x(int n) compares 1'bx literal.
        talos.sv.symbol.subroutine @f0 <{default_lifetime = 1 : i32, hierarchical_name = "t.f0", node_id = 5 : i64, return_variable_path = "t.f0.f0", return_variable_symbol = @r::@t::@b::@f0::@r0, semantic_type = !fn, subroutine_kind = 0 : i32}> {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 6 : i64}> {
            talos.sv.expression.binary_op <{node_id = 7 : i64, operator_kind = 11 : i32, semantic_type = !b}> attributes {elaborated_constant = "1'b0"} {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 8 : i64, semantic_type = !l}> attributes {two_state_pattern = "1'bx"} {}
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 9 : i64, semantic_type = !l}> {}
            }
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.f0.f0", referenced_symbol = @r::@t::@b::@f0::@r0, semantic_type = !i}> {}
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "t.f0.n", referenced_symbol = @r::@t::@b::@f0::@n0, semantic_type = !i}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !i}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "t.f0.f0", referenced_symbol = @r::@t::@b::@f0::@r0, semantic_type = !i}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 17 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @n0 <{direction = 0 : i32, hierarchical_name = "t.f0.n", lifetime = 1 : i32, node_id = 18 : i64, semantic_type = !i}> {}
          talos.sv.symbol.variable @r0 <{hierarchical_name = "t.f0.f0", is_compiler_generated, lifetime = 1 : i32, node_id = 19 : i64, semantic_type = !i}> {}
        }
        // unit_1: has_uninit(int n) reads uninitialized automatic logic u.
        talos.sv.symbol.subroutine @f1 <{hierarchical_name = "t.f1", node_id = 20 : i64, semantic_type = !fn, subroutine_kind = 0 : i32}> {
          talos.sv.statement.list <{node_id = 21 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 22 : i64, referenced_path = "t.f1.u", referenced_symbol = @r::@t::@b::@f1::@u1}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 23 : i64}> {
              talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 11 : i32, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.f1.u", referenced_symbol = @r::@t::@b::@f1::@u1, semantic_type = !l}> {}
                talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 26 : i64, semantic_type = !l}> {}
              }
              talos.sv.statement.return <{node_id = 27 : i64}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "t.f1.n", referenced_symbol = @r::@t::@b::@f1::@n1, semantic_type = !i}> {}
              }
              talos.sv.statement.return <{node_id = 29 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 30 : i64, semantic_type = !i}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @n1 <{direction = 0 : i32, hierarchical_name = "t.f1.n", node_id = 31 : i64, semantic_type = !i}> {}
          talos.sv.symbol.variable @u1 <{hierarchical_name = "t.f1.u", node_id = 33 : i64, semantic_type = !l}> {}
        }
        // unit_2: clean(int n) pure two-state.
        talos.sv.symbol.subroutine @f2 <{hierarchical_name = "t.f2", node_id = 34 : i64, semantic_type = !fn, subroutine_kind = 0 : i32}> {
          talos.sv.statement.return <{node_id = 35 : i64}> {
            talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.f2.n", referenced_symbol = @r::@t::@b::@f2::@n2, semantic_type = !i}> {}
          }
          talos.sv.symbol.formal_argument @n2 <{direction = 0 : i32, hierarchical_name = "t.f2.n", node_id = 37 : i64, semantic_type = !i}> {}
        }
        talos.sv.symbol.variable @data <{hierarchical_name = "t.data", lifetime = 1 : i32, node_id = 39 : i64, semantic_type = !v}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "t.y", lifetime = 1 : i32, node_id = 43 : i64, semantic_type = !b}> {}
        talos.sv.symbol.variable @z <{hierarchical_name = "t.z", lifetime = 1 : i32, node_id = 44 : i64, semantic_type = !b}> {}
        talos.sv.symbol.variable @w <{hierarchical_name = "t.w", lifetime = 1 : i32, node_id = 45 : i64, semantic_type = !b}> {}
        talos.sv.symbol.procedural_block @p1 <{hierarchical_name = "t", node_id = 69 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !b}> {}
              talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "t.data", referenced_symbol = @r::@t::@b::@data, semantic_type = !v}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f0", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 75 : i64, referenced_symbol = @r::@t::@b::@f0, semantic_type = !i, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0"} {
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 76 : i64, semantic_type = !i}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @p2 <{hierarchical_name = "t", node_id = 77 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 78 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "t.z", referenced_symbol = @r::@t::@b::@z, semantic_type = !b}> {}
              talos.sv.expression.element_select <{node_id = 81 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "t.data", referenced_symbol = @r::@t::@b::@data, semantic_type = !v}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f1", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 83 : i64, referenced_symbol = @r::@t::@b::@f1, semantic_type = !i, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0"} {
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 84 : i64, semantic_type = !i}> {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @p3 <{hierarchical_name = "t", node_id = 85 : i64, procedure_kind = 3 : i32}> {
          talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !b}> {
              talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "t.w", referenced_symbol = @r::@t::@b::@w, semantic_type = !b}> {}
              talos.sv.expression.element_select <{node_id = 89 : i64, semantic_type = !b}> {
                talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "t.data", referenced_symbol = @r::@t::@b::@data, semantic_type = !v}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f2", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 91 : i64, referenced_symbol = @r::@t::@b::@f2, semantic_type = !i, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "1"} {
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 92 : i64, semantic_type = !i}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
