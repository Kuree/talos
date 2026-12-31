// REQUIRES: z3
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// class Child; rand bit [2:0] t; rand bit [1:0] v; constraint c { t < 2; v < 2; v[0] != t[0]; } endclass
// class Parent; rand Child child; endclass
// item.child.t.rand_mode(0); ok = item.randomize();
//
// IEEE 1800-2023 18.5.8, 18.8: a variable that is disabled in the nested object
// is a state variable of the constraints. A candidate from the table of
// solutions replaces it, so it is taken without a check only if every variable
// is active. An object that is absent (ID 0) has no variable.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: cf.br ^[[T:bb[0-9]+]]({{.*}} : !simulation.packed_array<2 : 0 x i1>, i1, i64)
// CHECK: ^[[T]](%{{.*}}: !simulation.packed_array<2 : 0 x i1>, %[[T_ACTIVE:.*]]: i1, %[[T_ID:.*]]: i64):
// CHECK: %[[T_ABSENT:.*]] = arith.cmpi eq, %[[T_ID]], %{{.*}} : i64
// CHECK: %[[T_FREE:.*]] = arith.ori %[[T_ACTIVE]], %[[T_ABSENT]] : i1
// CHECK: %[[FREE:.*]] = arith.andi %{{.*}}, %[[T_FREE]] : i1
// CHECK: cf.br ^[[V:bb[0-9]+]]({{.*}} : !simulation.packed_array<1 : 0 x i1>, i1, i64)
// CHECK: ^[[V]](%{{.*}}: !simulation.packed_array<1 : 0 x i1>, %[[V_ACTIVE:.*]]: i1, %[[V_ID:.*]]: i64):
// CHECK: %[[V_ABSENT:.*]] = arith.cmpi eq, %[[V_ID]], %{{.*}} : i64
// CHECK: %[[V_FREE:.*]] = arith.ori %[[V_ACTIVE]], %[[V_ABSENT]] : i1
// CHECK: %[[ALL_FREE:.*]] = arith.andi %[[FREE]], %[[V_FREE]] : i1
// CHECK: cf.cond_br %[[ALL_FREE]], ^bb{{[0-9]+}}(%{{.*}} : i64), ^bb

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.Child <{bitstream_width = 5 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Child", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Child", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Child>, this_variable_path = "top.Child::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s39.this}> {
          talos.sv.symbol.class_property @s6.t <{hierarchical_name = "top.Child::t", name = "t", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
          talos.sv.symbol.class_property @s7.v <{hierarchical_name = "top.Child::v", name = "v", node_id = 7 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
          talos.sv.symbol.constraint_block @s8.c <{hierarchical_name = "top.Child::c", name = "c", node_id = 8 : i64, this_variable_path = "top.Child::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s8.c::@s9.this}> {
            talos.sv.constraint.list <{item_count = 3 : i64, node_id = 9 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 10 : i64}> {
                talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.Child::t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s6.t, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.conversion <{node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd2", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 16 : i64}> {
                talos.sv.expression.binary_op <{node_id = 17 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.Child::v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s7.v, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd2", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 22 : i64}> {
                talos.sv.expression.binary_op <{node_id = 23 : i64, operator_kind = 10 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 24 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.Child::v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s7.v, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                  talos.sv.expression.element_select <{node_id = 27 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.Child::t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s6.t, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {}
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 29 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "top.Child::c.this", is_compiler_generated, is_const, name = "this", node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Child>}> {}
          }
          talos.sv.symbol.variable @s39.this <{hierarchical_name = "top.Child::this", is_compiler_generated, is_const, name = "this", node_id = 90 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Child>}> {}
        }
        talos.sv.type.class_type @s22.Parent <{bitstream_width = 5 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Parent", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Parent", node_id = 51 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>, this_variable_path = "top.Parent::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s22.Parent::@s40.this}> {
          talos.sv.symbol.class_property @s23.child <{hierarchical_name = "top.Parent::child", name = "child", node_id = 52 : i64, rand_mode = 1 : i32, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Child>}> {}
          talos.sv.symbol.variable @s40.this <{hierarchical_name = "top.Parent::this", is_compiler_generated, is_const, name = "this", node_id = 91 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>}> {}
        }
        talos.sv.symbol.variable @s36.item <{hierarchical_name = "top.item", lifetime = 1 : i32, name = "item", node_id = 73 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 74 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s37.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 75 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s38 <{hierarchical_name = "top", node_id = 76 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 77 : i64}> {
            talos.sv.statement.list <{node_id = 78 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 79 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 80 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 81 : i64, referenced_path = "top.Child::t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Child::@s6.t, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false, member_name = "t"} {
                    talos.sv.expression.member_access <{node_id = 82 : i64, referenced_path = "top.Parent::child", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.Parent::@s23.child, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Child>}> attributes {is_signed = false, member_name = "child"} {
                      talos.sv.expression.named_value <{node_id = 83 : i64, referenced_path = "top.item", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.item, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>}> attributes {is_signed = false} {}
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 84 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 85 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 86 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 87 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s37.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 88 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.item", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.item, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s22.Parent>}> attributes {is_signed = false} {}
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
