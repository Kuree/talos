// RUN: %if compiled-sampler %{ talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=CHECK --check-prefix=PLAN %}
// RUN: %if !compiled-sampler %{ talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=CHECK --check-prefix=FALLBACK %}
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   --convert-talos-sim-processes-to-llvm-coroutines -o /dev/null
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' \
// RUN:   '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 96 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s9.this}> {
        talos.sv.symbol.class_property @s4.a <{hierarchical_name = "C::a", name = "a", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @s5.b <{hierarchical_name = "C::b", name = "b", node_id = 5 : i64, rand_mode = 2 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @s6.c <{hierarchical_name = "C::c", name = "c", node_id = 6 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.constraint_block @s7.keep <{hierarchical_name = "C::keep", name = "keep", node_id = 7 : i64, this_variable_path = "C::keep.this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s7.keep::@s8.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
              talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.binary_op <{node_id = 12 : i64, operator_kind = 0 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "C::a", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.a, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "C::b", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "C::c", referenced_symbol = @s1.$root::@s2::@s3.C::@s6.c, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "20", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s8.this <{hierarchical_name = "C::keep.this", is_compiler_generated, is_const, name = "this", node_id = 17 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
        }
        talos.sv.symbol.variable @s9.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 18 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
      talos.sv.type.class_type @s20.D <{base_class = !talos.class_handle<@s1.$root::@s2::@s3.C>, bitstream_width = 128 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "D", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D", node_id = 100 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.D>, this_variable_path = "D::this", this_variable_symbol = @s1.$root::@s2::@s20.D::@s23.this}> {
        talos.sv.symbol.class_property @s21.d <{hierarchical_name = "D::d", name = "d", node_id = 101 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.constraint_block @s22.derived_keep <{hierarchical_name = "D::derived_keep", name = "derived_keep", node_id = 102 : i64, this_variable_path = "D::derived_keep.this", this_variable_symbol = @s1.$root::@s2::@s20.D::@s22.derived_keep::@s24.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 103 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 104 : i64}> {
              talos.sv.expression.binary_op <{node_id = 105 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "D::d", referenced_symbol = @s1.$root::@s2::@s20.D::@s21.d, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "30", is_declared_unsized = true, node_id = 107 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "D::derived_keep.this", is_compiler_generated, is_const, name = "this", node_id = 108 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.D>}> {
          }
        }
        talos.sv.symbol.variable @s23.this <{hierarchical_name = "D::this", is_compiler_generated, is_const, name = "this", node_id = 109 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.D>}> {
        }
      }
    }
    talos.sv.symbol.instance @s10.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 19 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s11.top <{hierarchical_name = "top", name = "top", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s12.object <{hierarchical_name = "top.object", lifetime = 1 : i32, name = "object", node_id = 21 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 22 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 23 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 24 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = true, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s10.top::@s11.top}> attributes {is_signed = true} {
              talos.sv.constraint.list <{item_count = 1 : i64, node_id = 110 : i64}> {
                talos.sv.constraint.expression <{is_soft = false, node_id = 111 : i64}> {
                  talos.sv.expression.binary_op <{node_id = 112 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "C::b", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "10", is_declared_unsized = true, node_id = 114 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.object", referenced_symbol = @s1.$root::@s10.top::@s11.top::@s12.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "C::b", referenced_symbol = @s1.$root::@s2::@s3.C::@s5.b, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "C::c", referenced_symbol = @s1.$root::@s2::@s3.C::@s6.c, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
        }
      }
    }
  }
}

// The explicit list is the complete temporary random-variable set. The
// ordinary rand property `a` is loaded as constraint state, `b` keeps its
// declared randc behavior, and non-rand `c` becomes random for this call.
// A base-typed receiver gets derived-first dynamic plans; the unlisted derived
// rand property `d` is state in the derived plan. The inline `b < 10`
// constraint survives property-name removal and cloning into both plans. The
// object's persistent rand_mode mask is deliberately not read.

// CHECK: simulation.class.field @__talos_class_s3_C_field_0 {{.*}} <{debug_name = "a"
// CHECK: simulation.class.field @__talos_class_s3_C_field_1 {{.*}} <{debug_name = "b"
// CHECK: simulation.class.field @__talos_class_s3_C_field_1_randc_key
// CHECK: simulation.class.field @__talos_class_s3_C_field_1_randc_position
// CHECK: simulation.class.field @__talos_class_s3_C_field_4 {{.*}} <{debug_name = "c"
// CHECK: simulation.class.field @__talos_class_s20_D_field_0 {{.*}} <{debug_name = "d"
// CHECK-LABEL: simulation.func private @unit_1
// CHECK: %[[OBJECT:.*]] = simulation.ref.load {{.*}} -> !simulation.class_handle<@__talos_class_s3_C>
// CHECK: %[[IS_D:.*]] = simulation.class.is_instance %[[OBJECT]] is @__talos_class_s20_D
// CHECK: cf.cond_br %[[IS_D]]
// CHECK: %[[DERIVED:.*]] = simulation.class.cast %[[OBJECT]] {{.*}} to !simulation.class_handle<@__talos_class_s20_D>
// CHECK-NEXT: %[[D_B_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_1]
// CHECK-NEXT: %[[D_KEY_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_1_randc_key]
// CHECK-NEXT: %[[D_POS_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_1_randc_position]
// CHECK-NEXT: %[[D_DOMAIN_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_1_randc_domain]
// CHECK-NEXT: %[[D_C_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_4]
// FALLBACK: %[[IS_C:.*]] = simulation.class.is_instance %[[OBJECT]] is @__talos_class_s3_C
// CHECK: %[[D_A_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s3_C_field_0]
// CHECK-NEXT: %[[D_A_VALUE:.*]] = simulation.managed.load %[[D_A_REF]]
// CHECK-NEXT: %[[D_A_CAPTURE:.*]] = arith.extui %[[D_A_VALUE]] : i32 to i64
// CHECK: %[[D_STATE_REF:.*]] = simulation.class.field_ref %[[DERIVED]][@__talos_class_s20_D_field_0]
// CHECK-NEXT: %[[D_STATE_VALUE:.*]] = simulation.managed.load %[[D_STATE_REF]]
// CHECK: %[[D_STATE_GUARD:.*]] = arith.cmpi slt, %[[D_STATE_VALUE]],
// CHECK-NEXT: %[[D_GUARD_CAPTURE:.*]] = arith.extui %[[D_STATE_GUARD]] : i1 to i64
// The inline predicate joins the compiled completion relation. Frozen a and
// the derived state limit are captured before cyclic acceptance and commit.
// PLAN: simulation.random.cycle_sample
// PLAN: %[[IS_C:.*]] = simulation.class.is_instance %[[OBJECT]] is @__talos_class_s3_C
// CHECK: simulation.random.solve
// PLAN-SAME: %[[D_A_CAPTURE]], %[[D_GUARD_CAPTURE]] <{program
// FALLBACK-SAME: captures(
// CHECK: simulation.managed.store {{.*}} to %[[D_B_REF]]
// PLAN-NEXT: simulation.managed.store {{.*}} to %[[D_DOMAIN_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[D_KEY_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[D_POS_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[D_C_REF]]
// CHECK: %[[C_B_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_1]
// CHECK-NEXT: %[[C_KEY_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_1_randc_key]
// CHECK-NEXT: %[[C_POS_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_1_randc_position]
// CHECK-NEXT: %[[C_DOMAIN_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_1_randc_domain]
// CHECK-NEXT: %[[C_C_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_4]
// CHECK: %[[C_A_REF:.*]] = simulation.class.field_ref %[[OBJECT]][@__talos_class_s3_C_field_0]
// CHECK-NEXT: %[[C_A_VALUE:.*]] = simulation.managed.load %[[C_A_REF]]
// CHECK-NEXT: %[[C_A_CAPTURE:.*]] = arith.extui %[[C_A_VALUE]] : i32 to i64
// CHECK: simulation.random.solve
// PLAN-SAME: %[[C_A_CAPTURE]] <{program
// FALLBACK-SAME: captures(
// CHECK: simulation.managed.store {{.*}} to %[[C_B_REF]]
// PLAN-NEXT: simulation.managed.store {{.*}} to %[[C_DOMAIN_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[C_KEY_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[C_POS_REF]]
// CHECK-NEXT: simulation.managed.store {{.*}} to %[[C_C_REF]]
// CHECK-NOT: simulation.class.field_ref {{.*}}[@__talos_class_s3_C_field___talos_rand_mode]
// CHECK-NOT: simulation.managed.store {{.*}} to %[[D_A_REF]]
// CHECK-NOT: simulation.managed.store {{.*}} to %[[D_STATE_REF]]
// CHECK-NOT: simulation.managed.store {{.*}} to %[[C_A_REF]]
