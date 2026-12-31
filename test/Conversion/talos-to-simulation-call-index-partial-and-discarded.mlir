// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s

// Verifies lowering of:
// 1) A partially out-of-range constant part-select with an observable index
//    call: `always_comb yp = v[ix(3) +: ix(2)]` watches only v[3] and runs only ix(3).
// 2) A concatenation select with a call in its discarded operand:
//    `always_comb yz = {sample(), lo}[ix(0)]` keeps call sensitivity on
//    `sample()` and watches both `flag` and `lo`.
// 3) A concatenation select whose selected operand is an expression:
//    `always_comb yx = {hi, ~lo}[ix(0)]` watches only `lo` and runs ix(0).

// CHECK-DAG: simulation.storage.decl [[V:[0-9]+]] in 1 : !simulation.packed_array<3 : 0 x i1> design hierarchy "top.v"
// CHECK-DAG: simulation.storage.decl [[FLAG:[0-9]+]] in 1 : i1 design hierarchy "top.flag"
// CHECK-DAG: simulation.storage.decl [[LO:[0-9]+]] in 1 : i1 design hierarchy "top.lo"

// unit_2: always_comb yp = v[ix(3) +: ix(2)] watches only bit 3 of v.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[V2:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<3 : 0 x i1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[V]] : i64}
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.call @unit_0(
// CHECK: %[[V3:.+]] = simulation.ref.extract %[[V2]] from 3
// CHECK-NEXT: simulation.suspend.change %[[V3]]

// unit_3: always_comb yz = {sample(), lo}[ix(0)] watches both flag and lo.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK-SAME: %[[LO3:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK-SAME: %[[F3:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[FLAG]] : i64}
// CHECK: simulation.call @unit_1(
// CHECK: simulation.call @unit_0(
// CHECK: simulation.suspend.any %[[LO3]], %[[F3]]

// unit_4: always_comb yx = {hi, ~lo}[ix(0)] watches only lo.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK-SAME: %[[LO4:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = [[LO]] : i64}
// CHECK: simulation.call @unit_0(
// CHECK: simulation.suspend.change %[[LO4]]

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!two = !talos.ranged_packed_array<1 : 0 x !bit>
!four = !talos.ranged_packed_array<3 : 0 x !bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !four}> {}
        talos.sv.symbol.variable @s6.yp <{hierarchical_name = "top.yp", lifetime = 1 : i32, name = "yp", node_id = 6 : i64, semantic_type = !two}> {}
        talos.sv.symbol.variable @s7.hi <{hierarchical_name = "top.hi", lifetime = 1 : i32, name = "hi", node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s8.lo <{hierarchical_name = "top.lo", lifetime = 1 : i32, name = "lo", node_id = 8 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s9.flag <{hierarchical_name = "top.flag", lifetime = 1 : i32, name = "flag", node_id = 9 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s10.seen <{hierarchical_name = "top.seen", lifetime = 1 : i32, name = "seen", node_id = 10 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s11.yz <{hierarchical_name = "top.yz", lifetime = 1 : i32, name = "yz", node_id = 11 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s12.yx <{hierarchical_name = "top.yx", lifetime = 1 : i32, name = "yx", node_id = 12 : i64, semantic_type = !bit}> {}
        // unit_0: function automatic int ix(int n); $display; return n; endfunction
        talos.sv.symbol.subroutine @s13.ix <{hierarchical_name = "top.ix", name = "ix", node_id = 13 : i64, return_variable_path = "top.ix.ix", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix::@s15.ix, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 14 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 16 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.ix", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix}> attributes {is_signed = false} {}
            }
            talos.sv.statement.return <{node_id = 17 : i64}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.ix.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix::@s14.n, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s14.n <{direction = 0 : i32, hierarchical_name = "top.ix.n", name = "n", node_id = 19 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s15.ix <{hierarchical_name = "top.ix.ix", is_compiler_generated, name = "ix", node_id = 20 : i64, semantic_type = !int}> {}
        }
        // unit_1: function automatic bit sample(); seen = flag; return flag; endfunction
        talos.sv.symbol.subroutine @s16.sample <{hierarchical_name = "top.sample", name = "sample", node_id = 21 : i64, return_variable_path = "top.sample.sample", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s16.sample::@s17.sample, semantic_type = !talos.subroutine<() -> !bit, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 24 : i64, semantic_type = !bit}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.seen", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.seen, semantic_type = !bit}> {}
                talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.flag, semantic_type = !bit}> {}
              }
            }
            talos.sv.statement.return <{node_id = 27 : i64}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.flag", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.flag, semantic_type = !bit}> {}
            }
          }
          talos.sv.symbol.variable @s17.sample <{hierarchical_name = "top.sample.sample", is_compiler_generated, name = "sample", node_id = 29 : i64, semantic_type = !bit}> {}
        }
        // unit_2: always_comb yp = v[ix(3) +: ix(2)];
        talos.sv.symbol.procedural_block @s18 <{hierarchical_name = "top", node_id = 30 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 31 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !two}> {
              talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.yp", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.yp, semantic_type = !two}> {}
              talos.sv.expression.range_select <{node_id = 34 : i64, selection_kind = 1 : i32, semantic_type = !two}> {
                talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.v, semantic_type = !four}> {}
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 36 : i64, referenced_path = "top.ix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "3", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 37 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 38 : i64, referenced_path = "top.ix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "2", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 61 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        // unit_3: always_comb yz = {sample(), lo}[ix(0)];
        talos.sv.symbol.procedural_block @s19 <{hierarchical_name = "top", node_id = 39 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 40 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.yz", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.yz, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 43 : i64, semantic_type = !bit}> {
                talos.sv.expression.concatenation <{node_id = 44 : i64, semantic_type = !two}> {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "sample", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 45 : i64, referenced_path = "top.sample", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s16.sample, semantic_type = !bit, subroutine_kind = 0 : i32}> {}
                  talos.sv.expression.named_value <{node_id = 46 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.lo, semantic_type = !bit}> {}
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 47 : i64, referenced_path = "top.ix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 48 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
        // unit_4: always_comb yx = {hi, ~lo}[ix(0)];
        talos.sv.symbol.procedural_block @s20 <{hierarchical_name = "top", node_id = 49 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 50 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !bit}> {
              talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.yx", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.yx, semantic_type = !bit}> {}
              talos.sv.expression.element_select <{node_id = 53 : i64, semantic_type = !bit}> {
                talos.sv.expression.concatenation <{node_id = 54 : i64, semantic_type = !two}> {
                  talos.sv.expression.named_value <{node_id = 55 : i64, referenced_path = "top.hi", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.hi, semantic_type = !bit}> {}
                  talos.sv.expression.unary_op <{node_id = 56 : i64, operator_kind = 4 : i32, semantic_type = !bit}> {
                    talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.lo", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.lo, semantic_type = !bit}> {}
                  }
                }
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "ix", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 58 : i64, referenced_path = "top.ix", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.ix, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "0", is_signed = true} {
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 59 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
