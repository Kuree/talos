// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A wait depends on everything that the evaluation of its condition reads (IEEE
// 1800-2023 9.4.3), as whether a static constraint is on, which
// constraint_mode() changes for all objects (18.9, 18.5.10). That is the second
// variable that the wait observes.
//
//   module top;
//     class C;
//       rand bit x;
//       static constraint b { x == 0; }
//       constraint c { x == 1; }
//     endclass
//     C c = new;
//     initial wait (c.randomize() == 1);
//   endmodule

// CHECK: simulation.storage.decl 1 in {{.*}} hierarchy "top.C::b.__talos_constraint_mode"
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: simulation.suspend.observe {{%.+}}, {{%.+}}, %arg1, %arg2 conditions 0 {{.*}} {schedule.condition_wait}

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s24.this}> {
          talos.sv.symbol.class_property @s6.x <{hierarchical_name = "top.C::x", name = "x", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !bit}> {
          }
          talos.sv.symbol.constraint_block @s7.b <{hierarchical_name = "top.C::b", is_static, name = "b", node_id = 7 : i64}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.C::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.x, semantic_type = !bit}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd0", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "0", node_id = 14 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.constraint_block @s8.c <{hierarchical_name = "top.C::c", name = "c", node_id = 15 : i64, this_variable_path = "top.C::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s8.c::@s9.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 16 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 17 : i64}> {
                talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.C::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.x, semantic_type = !bit}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !bit>}> attributes {folded_constant = "32'd1", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 22 : i64, semantic_type = !int}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "top.C::c.this", is_compiler_generated, is_const, name = "this", node_id = 23 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 53 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          }
        }
        talos.sv.symbol.variable @s22.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 44 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 45 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {
          }
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 46 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 47 : i64}> {
            talos.sv.expression.binary_op <{node_id = 48 : i64, operator_kind = 9 : i32, semantic_type = !bit}> attributes {is_signed = false} {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 49 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 50 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {
                }
              }
              talos.sv.expression.integer_literal <{constant_value = "1", node_id = 51 : i64, semantic_type = !int}> attributes {is_signed = true} {
              }
            }
            talos.sv.statement.empty <{node_id = 52 : i64}> {
            }
          }
        }
      }
    }
  }
}
