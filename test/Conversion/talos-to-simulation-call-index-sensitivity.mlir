// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

//   function int held(int n); if (n > 0) held = n; endfunction
//   bit hi, lo, en, c, l;
//   wire y, z = {hi, lo}[held(0)];
//   assign y = {hi, lo}[held(0)];
//   always_comb c = {hi, lo}[held(0)];
//   always_latch if (en) l = {hi, lo}[held(0)];
// `held` reads its saved return value when n <= 0 (IEEE 1800-2023 13.4.2), so
// `held(0)` is dynamic everywhere: continuous assignments, net initializers,
// always_comb, and always_latch all wait for every operand the run-time index
// can select (9.2.2.2.1, 9.2.2.3, 10.3.1, 10.3.2, 11.5.3).

// CHECK-DAG: simulation.storage.decl [[HI:[0-9]+]] in 1 : i1 design hierarchy "top.hi"
// CHECK-DAG: simulation.storage.decl [[LO:[0-9]+]] in 1 : i1 design hierarchy "top.lo"
// CHECK-DAG: simulation.storage.decl [[EN:[0-9]+]] in 1 : i1 design hierarchy "top.en"

// Net initializer watches both hi and lo.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[Z_HI:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[HI]] : i64}
// CHECK-SAME: %[[Z_LO:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK: simulation.suspend.any %[[Z_HI]], %[[Z_LO]]

// Continuous assignment watches both hi and lo.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[Y_HI:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[HI]] : i64}
// CHECK-SAME: %[[Y_LO:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK: simulation.suspend.any %[[Y_HI]], %[[Y_LO]]

// always_comb watches both hi and lo because held(0) is dynamic.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[C_HI:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[HI]] : i64}
// CHECK-SAME: %[[C_LO:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK: simulation.suspend.any %[[C_HI]], %[[C_LO]]

// always_latch watches en, hi, and lo because held(0) is dynamic.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[L_HI:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[HI]] : i64}
// CHECK-SAME: %[[L_LO:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK-SAME: %[[L_EN:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[EN]] : i64}
// CHECK: simulation.suspend.any %[[L_EN]], %[[L_HI]], %[[L_LO]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!two = !talos.ranged_packed_array<1 : 0 x !bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.held <{default_lifetime = 1 : i32, hierarchical_name = "top.held", name = "held", node_id = 5 : i64, return_variable_path = "top.held.held", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.held::@s7.held, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 6 : i64}> {
            talos.sv.expression.binary_op <{node_id = 7 : i64, operator_kind = 14 : i32, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.held.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held::@s6.n, semantic_type = !int}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 9 : i64, semantic_type = !int}> attributes {is_signed = true} {}
            }
            talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !int}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.held.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held::@s7.held, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.held.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held::@s6.n, semantic_type = !int}> {}
              }
            }
          }
          talos.sv.symbol.formal_argument @s6.n <{direction = 0 : i32, hierarchical_name = "top.held.n", lifetime = 1 : i32, name = "n", node_id = 14 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s7.held <{hierarchical_name = "top.held.held", is_compiler_generated, lifetime = 1 : i32, name = "held", node_id = 15 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @s8.hi <{hierarchical_name = "top.hi", lifetime = 1 : i32, name = "hi", node_id = 16 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s9.lo <{hierarchical_name = "top.lo", lifetime = 1 : i32, name = "lo", node_id = 17 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s10.en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 18 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s11.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 19 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s12.l <{hierarchical_name = "top.l", lifetime = 1 : i32, name = "l", node_id = 20 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.net @s13.y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @s14.z <{hierarchical_name = "top.z", is_implicit = false, name = "z", net_kind = 1 : i32, node_id = 22 : i64, semantic_type = !logic}> {
          talos.sv.expression.conversion <{node_id = 23 : i64, semantic_type = !logic}> attributes {is_implicit = true, is_signed = false} {
            talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.concatenation <{node_id = 25 : i64, semantic_type = !two}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !bit}> attributes {is_signed = false} {}
                talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.lo, semantic_type = !bit}> attributes {is_signed = false} {}
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "held", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 28 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.continuous_assign @s15 <{hierarchical_name = "top", node_id = 30 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !logic}> attributes {is_signed = false} {
            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.y, semantic_type = !logic}> attributes {is_signed = false} {}
            talos.sv.expression.conversion <{node_id = 33 : i64, semantic_type = !logic}> attributes {is_implicit = true, is_signed = false} {
              talos.sv.expression.element_select <{node_id = 34 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.concatenation <{node_id = 35 : i64, semantic_type = !two}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !bit}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.lo, semantic_type = !bit}> attributes {is_signed = false} {}
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "held", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 38 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 39 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.c, semantic_type = !bit}> attributes {is_signed = false} {}
              talos.sv.expression.element_select <{node_id = 44 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.concatenation <{node_id = 45 : i64, semantic_type = !two}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !bit}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 47 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.lo, semantic_type = !bit}> attributes {is_signed = false} {}
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "held", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 48 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 49 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s17 <{hierarchical_name = "top", node_id = 50 : i64, procedure_kind = 4 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 51 : i64}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.en", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.en, semantic_type = !bit}> attributes {is_signed = false} {}
            talos.sv.statement.expression_statement <{node_id = 53 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 54 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.l", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.l, semantic_type = !bit}> attributes {is_signed = false} {}
                talos.sv.expression.element_select <{node_id = 56 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.concatenation <{node_id = 57 : i64, semantic_type = !two}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hi, semantic_type = !bit}> attributes {is_signed = false} {}
                    talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.lo, semantic_type = !bit}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "held", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 60 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.held, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {}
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
