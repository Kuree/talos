// RUN: talos-opt %s --lower-talos-to-sim=opt-level=0 | FileCheck %s
// RUN: talos-opt %s --talos-sim-prepare --test-talos-inferred-waits -o /dev/null | FileCheck %s --check-prefix=NAMES
// NAMES: always_comb {top.v<0+1>}
// NAMES-NEXT: always_comb {top.w<2+1>}
// NAMES-NEXT: always_comb {top.u}

//   function automatic int f(int n); $display; return n; endfunction
//   bit [3:0] v, w, u;
//   bit y, z;
//   always_comb v[f(1) + (1'bx === 1'bx)] = v[0];
//   always_comb y = w[f(1) + (1'bx === 1'bx)];
//   always_comb z = u[f(1) + 1'bx];
// In four-state elaboration an X consumed by === still leaves a known index
// for the longest static prefix of both reads and writes (IEEE 1800-2023
// 9.2.2.2.1, 11.4.5, 11.5.3). An invalid constant address selects
// no bits (11.5.1).

// Write to v[2] leaves v[0] in the wait.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %[[V:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<3 : 0 x i1>>
// CHECK: %[[V0:.+]] = simulation.ref.extract %[[V]] from 0 : !simulation.ref<!simulation.packed_array<3 : 0 x i1>> -> !simulation.ref<i1>
// CHECK-NEXT: simulation.suspend.change %[[V0]]

// Read of w[2] watches only bit 2.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK-SAME: %[[W:arg[0-9]+]]: !simulation.ref<!simulation.packed_array<3 : 0 x i1>>
// CHECK: %[[W2:.+]] = simulation.ref.extract %[[W]] from 2 : !simulation.ref<!simulation.packed_array<3 : 0 x i1>> -> !simulation.ref<i1>
// CHECK-NEXT: simulation.suspend.change %[[W2]]

// The call still runs once. No bit of u can change the result.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.call @unit_0(
// CHECK-NOT: simulation.call
// CHECK: %[[ZERO:.*]] = arith.constant {{.*}}false
// CHECK: simulation.ref.store %[[ZERO]]
// CHECK-NOT: simulation.suspend.change

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic1 = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!u32 = !talos.ranged_packed_array<31 : 0 x !bit>
!l32 = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>
!four = !talos.ranged_packed_array<3 : 0 x !bit>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.subroutine @s5.f <{hierarchical_name = "top.f", name = "f", node_id = 5 : i64, return_variable_path = "top.f.f", return_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s7.f, semantic_type = !talos.subroutine<(!int) -> !int, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 6 : i64}> {
            talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 8 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.f", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s5.f}> attributes {is_signed = false} {}
            }
            talos.sv.statement.return <{node_id = 9 : i64}> {
              talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.f.n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f::@s6.n, semantic_type = !int}> attributes {is_signed = true} {}
            }
          }
          talos.sv.symbol.formal_argument @s6.n <{direction = 0 : i32, hierarchical_name = "top.f.n", name = "n", node_id = 11 : i64, semantic_type = !int}> {}
          talos.sv.symbol.variable @s7.f <{hierarchical_name = "top.f.f", is_compiler_generated, name = "f", node_id = 12 : i64, semantic_type = !int}> {}
        }
        talos.sv.symbol.variable @s8.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 13 : i64, semantic_type = !four}> {}
        talos.sv.symbol.variable @s9.w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 14 : i64, semantic_type = !four}> {}
        talos.sv.symbol.variable @s10.u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 15 : i64, semantic_type = !four}> {}
        talos.sv.symbol.variable @s11.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 16 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s12.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 17 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.element_select <{node_id = 21 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.v, semantic_type = !four}> attributes {is_signed = false} {}
                talos.sv.expression.binary_op <{node_id = 23 : i64, operator_kind = 0 : i32, semantic_type = !u32}> attributes {folded_constant = "32'd2", is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 24 : i64, semantic_type = !u32}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 25 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 27 : i64, semantic_type = !u32}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.binary_op <{node_id = 28 : i64, operator_kind = 11 : i32, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 29 : i64, semantic_type = !logic1}> attributes {is_signed = false} {}
                      talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 30 : i64, semantic_type = !logic1}> attributes {is_signed = false} {}
                    }
                  }
                }
              }
              talos.sv.expression.element_select <{node_id = 31 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.v, semantic_type = !four}> attributes {is_signed = false} {}
                talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 33 : i64, semantic_type = !int}> attributes {is_signed = true} {}
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 34 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.y, semantic_type = !bit}> attributes {is_signed = false} {}
              talos.sv.expression.element_select <{node_id = 38 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 39 : i64, referenced_path = "top.w", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.w, semantic_type = !four}> attributes {is_signed = false} {}
                talos.sv.expression.binary_op <{node_id = 40 : i64, operator_kind = 0 : i32, semantic_type = !u32}> attributes {folded_constant = "32'd2", is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 41 : i64, semantic_type = !u32}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 42 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 43 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 44 : i64, semantic_type = !u32}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false} {
                    talos.sv.expression.binary_op <{node_id = 45 : i64, operator_kind = 11 : i32, semantic_type = !bit}> attributes {folded_constant = "1'b1", is_signed = false} {
                      talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 46 : i64, semantic_type = !logic1}> attributes {is_signed = false} {}
                      talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 47 : i64, semantic_type = !logic1}> attributes {is_signed = false} {}
                    }
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 48 : i64, procedure_kind = 3 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 49 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 50 : i64, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.z, semantic_type = !bit}> attributes {is_signed = false} {}
              talos.sv.expression.element_select <{node_id = 52 : i64, semantic_type = !bit}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.u", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.u, semantic_type = !four}> attributes {is_signed = false} {}
                talos.sv.expression.binary_op <{node_id = 54 : i64, operator_kind = 0 : i32, semantic_type = !l32}> attributes {folded_constant = "32'bx", is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 55 : i64, semantic_type = !l32}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 56 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.f, semantic_type = !int, subroutine_kind = 0 : i32}> attributes {folded_constant = "1", is_signed = true} {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 57 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 58 : i64, semantic_type = !l32}> attributes {folded_constant = "32'bx", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1'bx", node_id = 59 : i64, semantic_type = !logic1}> attributes {is_signed = false} {}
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
