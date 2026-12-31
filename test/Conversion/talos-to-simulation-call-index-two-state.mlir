// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Under --two-state, a constant select index whose functions read no design
// variable and no retained static state uses its elaborated value for both the
// selected bit and the longest static prefix (IEEE 1800-2023 11.2.1, 11.5.3,
// 13.4.3).

// CHECK-DAG: simulation.storage.decl [[DATA:[0-9]+]] in 1 : !simulation.packed_array<1 : 0 x i1> design hierarchy "top.data"

// initial: all three functions are constant and unobservable, so none runs and
// each uses its elaborated bit (0, 0, 1 -> ordinals 1, 1, 0).
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-NOT: simulation.call
// CHECK: %[[E0:.+]] = simulation.ref.subelement {{.*}}{{\[\[1\]\]}}
// CHECK: simulation.ref.load %[[E0]]
// CHECK: simulation.ref.load %[[E0]]
// CHECK: simulation.ref.subelement {{.*}}{{\[\[0\]\]}}
// CHECK-NOT: simulation.call

// always_comb with has_x(1) watches elaborated bit 0.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[D4:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.call
// CHECK: %[[B4:.+]] = simulation.ref.extract %[[D4]] from 0
// CHECK-NEXT: simulation.suspend.change %[[B4]]

// always_comb with has_uninit(1) watches elaborated bit 0.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK-SAME: %[[D5:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.call
// CHECK: %[[B5:.+]] = simulation.ref.extract %[[D5]] from 0
// CHECK-NEXT: simulation.suspend.change %[[B5]]

// always_comb with clean(1) watches elaborated bit 1.
// CHECK-LABEL: simulation.func private @unit_6(
// CHECK-SAME: %[[D6:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<1 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[DATA]] : i64}
// CHECK-NOT: simulation.call
// CHECK: %[[B1:.+]] = simulation.ref.extract %[[D6]] from 1
// CHECK-NEXT: simulation.suspend.change %[[B1]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic_two = !talos.integral<1, false, false, 0 : 0, logic>
!two = !talos.ranged_packed_array<1 : 0 x !bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        // unit_0: has_x(int n) -- uses 1'bx literal (two_state_pattern = "1'bx")
        talos.sv.symbol.subroutine @s5.has_x <{default_lifetime = 1 : i32, hierarchical_name = "top.has_x", name = "has_x", node_id = 5 : i64, return_variable_path = "top.has_x.has_x", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x::@s7.has_x, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 6 : i64}> {
            talos.sv.expression.binary_op <{node_id = 7 : i64, operator_kind = 11 : i32, semantic_type = !bit}> attributes {elaborated_constant = "1'b0", is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 8 : i64, semantic_type = !logic_two}> attributes {is_signed = false, two_state_pattern = "1'bx"} {}
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 9 : i64, semantic_type = !logic_two}> attributes {is_signed = false} {}
            }
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.has_x.has_x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x::@s7.has_x, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.has_x.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x::@s6.n, semantic_type = !int}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 15 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.has_x.has_x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x::@s7.has_x, semantic_type = !int}> {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.n <{direction = 0 : i32, hierarchical_name = "top.has_x.n", lifetime = 1 : i32, name = "n", node_id = 18 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s7.has_x <{hierarchical_name = "top.has_x.has_x", is_compiler_generated, lifetime = 1 : i32, name = "has_x", node_id = 19 : i64, semantic_type = !int}> {}
        }
        // unit_1: has_uninit(int n) -- reads uninitialized automatic logic u
        talos.sv.symbol.subroutine @s8.has_uninit <{hierarchical_name = "top.has_uninit", name = "has_uninit", node_id = 20 : i64, return_variable_path = "top.has_uninit.has_uninit", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit::@s10.has_uninit, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 21 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 22 : i64, referenced_path = "top.has_uninit.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit::@s11.u}> {}
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = true, node_id = 23 : i64}> {
              talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 11 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.has_uninit.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit::@s11.u, semantic_type = !logic_two}> attributes {is_signed = false} {}
                talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 26 : i64, semantic_type = !logic_two}> attributes {is_signed = false} {}
              }
              talos.sv.statement.return <{node_id = 27 : i64}> {
                talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.has_uninit.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit::@s9.n, semantic_type = !int}> {}
              }
              talos.sv.statement.return <{node_id = 29 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 30 : i64, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s9.n <{direction = 0 : i32, hierarchical_name = "top.has_uninit.n", name = "n", node_id = 31 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s10.has_uninit <{hierarchical_name = "top.has_uninit.has_uninit", is_compiler_generated, name = "has_uninit", node_id = 32 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s11.u <{hierarchical_name = "top.has_uninit.u", name = "u", node_id = 33 : i64, semantic_type = !logic_two}> {}
        }
        // unit_2: clean(int n) -- pure two-state
        talos.sv.symbol.subroutine @s12.clean <{hierarchical_name = "top.clean", name = "clean", node_id = 34 : i64, return_variable_path = "top.clean.clean", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s12.clean::@s14.clean, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.return <{node_id = 35 : i64}> {
            talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.clean.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.clean::@s13.n, semantic_type = !int}> {}
          }
          talos.sv.symbol.formal_argument @s13.n <{direction = 0 : i32, hierarchical_name = "top.clean.n", name = "n", node_id = 37 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s14.clean <{hierarchical_name = "top.clean.clean", is_compiler_generated, name = "clean", node_id = 38 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @s15.data <{hierarchical_name = "top.data", lifetime = 1 : i32, name = "data", node_id = 39 : i64, semantic_type = !two}> {}
        talos.sv.symbol.variable @s16.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 40 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s17.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 41 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s18.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 42 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s19.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 43 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s20.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 44 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s21.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 45 : i64, semantic_type = !bit}> {}
        // unit_3: initial
        talos.sv.symbol.procedural_block @s22 <{hierarchical_name = "top", node_id = 46 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 47 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 48 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 49 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.a, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 51 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "has_x", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 53 : i64, referenced_path = "top.has_x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0", is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 54 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s17.b, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 58 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "has_uninit", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 60 : i64, referenced_path = "top.has_uninit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0", is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 62 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 63 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s18.c, semantic_type = !bit}> {}
                talos.sv.expression.element_select <{node_id = 65 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 66 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "clean", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 67 : i64, referenced_path = "top.clean", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.clean, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "1", is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 68 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                  }
                }
              }
            }
          }
        }
        // unit_4: always_comb y = data[has_x(1)];
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 69 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 70 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 71 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 72 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s19.y, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 73 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 74 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "has_x", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 75 : i64, referenced_path = "top.has_x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.has_x, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 76 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        // unit_5: always_comb z = data[has_uninit(1)];
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 77 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 78 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 79 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 80 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s20.z, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 81 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 82 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "has_uninit", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 83 : i64, referenced_path = "top.has_uninit", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.has_uninit, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 84 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        // unit_6: always_comb w = data[clean(1)];
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 85 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 86 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 87 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 88 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.w, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 89 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 90 : i64, referenced_path = "top.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s15.data, semantic_type = !two}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "clean", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 91 : i64, referenced_path = "top.clean", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.clean, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {elaborated_constant = "1", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 92 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
