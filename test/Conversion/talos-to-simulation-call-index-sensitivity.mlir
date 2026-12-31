// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// A static function that conditionally writes its return variable (`held`) is
// dynamic even with a constant argument (IEEE 1800-2023 13.4.2), so net
// initializers, continuous assigns, always_comb, and always_latch wait for
// every operand of `{hi, lo}[held(0)]` (9.2.2.2.1, 9.2.2.3, 10.3.1, 10.3.2, 11.5.3).

// CHECK-DAG: simulation.storage.decl [[HI:[0-9]+]] in 1 : i1 design hierarchy "t.hi"
// CHECK-DAG: simulation.storage.decl [[LO:[0-9]+]] in 1 : i1 design hierarchy "t.lo"
// CHECK-DAG: simulation.storage.decl [[EN:[0-9]+]] in 1 : i1 design hierarchy "t.en"

// Net initializer, continuous assign, always_comb, and always_latch watch all operands.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[ZH:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[HI]] :
// CHECK-SAME: %[[ZL:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[LO]] :
// CHECK: simulation.suspend.any %[[ZH]], %[[ZL]]
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[YH:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[HI]] :
// CHECK-SAME: %[[YL:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[LO]] :
// CHECK: simulation.suspend.any %[[YH]], %[[YL]]
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[CH:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[HI]] :
// CHECK-SAME: %[[CL:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[LO]] :
// CHECK: simulation.suspend.any %[[CH]], %[[CL]]
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[LH:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[HI]] :
// CHECK-SAME: %[[LL:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[LO]] :
// CHECK-SAME: %[[LE:arg[0-9]+]]: !simulation.ref<i1> {{.*}}descriptor_id = [[EN]] :
// CHECK: simulation.suspend.any %[[LE]], %[[LH]], %[[LL]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!two = !talos.ranged_packed_array<1 : 0 x !bit>

talos.sv.symbol.definition @dt <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {}
talos.sv.symbol.root @r <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
  talos.sv.symbol.instance @t <{hierarchical_name = "t", name = "t", node_id = 2 : i64, referenced_path = "t", referenced_symbol = @dt}> {
    talos.sv.symbol.instance_body @b <{hierarchical_name = "t", name = "t", node_id = 3 : i64}> {
      talos.sv.symbol.subroutine @h <{default_lifetime = 1 : i32, hierarchical_name = "t.h", name = "h", node_id = 4 : i64, return_variable_symbol = @r::@t::@b::@h::@hr, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 5 : i64}> {
          talos.sv.expression.binary_op <{node_id = 6 : i64, operator_kind = 14 : i32, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 7 : i64, referenced_path = "t.h.n", referenced_symbol = @r::@t::@b::@h::@hn, semantic_type = !int}> {}
            talos.sv.expression.integer_literal <{constant_value = "0", node_id = 8 : i64, semantic_type = !int}> {}
          }
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> {
              talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.h.h", referenced_symbol = @r::@t::@b::@h::@hr, semantic_type = !int}> {}
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "t.h.n", referenced_symbol = @r::@t::@b::@h::@hn, semantic_type = !int}> {}
            }
          }
        }
        talos.sv.symbol.formal_argument @hn <{direction = 0 : i32, hierarchical_name = "t.h.n", lifetime = 1 : i32, name = "n", node_id = 13 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @hr <{hierarchical_name = "t.h.h", is_compiler_generated, lifetime = 1 : i32, name = "h", node_id = 14 : i64, semantic_type = !int}> {}
      }
      talos.sv.symbol.variable @hi <{hierarchical_name = "t.hi", lifetime = 1 : i32, name = "hi", node_id = 15 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.variable @lo <{hierarchical_name = "t.lo", lifetime = 1 : i32, name = "lo", node_id = 16 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.variable @en <{hierarchical_name = "t.en", lifetime = 1 : i32, name = "en", node_id = 17 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.variable @c <{hierarchical_name = "t.c", lifetime = 1 : i32, name = "c", node_id = 18 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.variable @l <{hierarchical_name = "t.l", lifetime = 1 : i32, name = "l", node_id = 19 : i64, semantic_type = !bit}> {}
      talos.sv.symbol.net @y <{hierarchical_name = "t.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 20 : i64, semantic_type = !logic}> {}
      talos.sv.symbol.net @z <{hierarchical_name = "t.z", is_implicit = false, name = "z", net_kind = 1 : i32, node_id = 21 : i64, semantic_type = !logic}> {
        talos.sv.expression.conversion <{node_id = 22 : i64, semantic_type = !logic}> {
          talos.sv.expression.element_select <{node_id = 23 : i64, semantic_type = !bit}> {
            talos.sv.expression.concatenation <{node_id = 24 : i64, semantic_type = !two}> {
              talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !bit}> {}
            }
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "h", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 27 : i64, referenced_symbol = @r::@t::@b::@h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0"} {
              talos.sv.expression.integer_literal <{constant_value = "0", node_id = 28 : i64, semantic_type = !int}> {}
            }
          }
        }
      }
      talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "t", node_id = 29 : i64}> {
        talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 30 : i64, semantic_type = !logic}> {
          talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "t.y", referenced_symbol = @r::@t::@b::@y, semantic_type = !logic}> {}
          talos.sv.expression.conversion <{node_id = 32 : i64, semantic_type = !logic}> {
            talos.sv.expression.element_select <{node_id = 33 : i64, semantic_type = !bit}> {
              talos.sv.expression.concatenation <{node_id = 34 : i64, semantic_type = !two}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !bit}> {}
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !bit}> {}
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "h", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 37 : i64, referenced_symbol = @r::@t::@b::@h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0"} {
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 38 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @pc <{hierarchical_name = "t", node_id = 39 : i64, procedure_kind = 3 : i32}> {
        talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !bit}> {
            talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "t.c", referenced_symbol = @r::@t::@b::@c, semantic_type = !bit}> {}
            talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !bit}> {
              talos.sv.expression.concatenation <{node_id = 44 : i64, semantic_type = !two}> {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !bit}> {}
                talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !bit}> {}
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "h", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 47 : i64, referenced_symbol = @r::@t::@b::@h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0"} {
                talos.sv.expression.integer_literal <{constant_value = "0", node_id = 48 : i64, semantic_type = !int}> {}
              }
            }
          }
        }
      }
      talos.sv.symbol.procedural_block @pl <{hierarchical_name = "t", node_id = 49 : i64, procedure_kind = 4 : i32}> {
        talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 50 : i64}> {
          talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "t.en", referenced_symbol = @r::@t::@b::@en, semantic_type = !bit}> {}
          talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 53 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "t.l", referenced_symbol = @r::@t::@b::@l, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 55 : i64, semantic_type = !bit}> {
                talos.sv.expression.concatenation <{node_id = 56 : i64, semantic_type = !two}> {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "t.hi", referenced_symbol = @r::@t::@b::@hi, semantic_type = !bit}> {}
                  talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "t.lo", referenced_symbol = @r::@t::@b::@lo, semantic_type = !bit}> {}
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "h", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 59 : i64, referenced_symbol = @r::@t::@b::@h, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0"} {
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 60 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
