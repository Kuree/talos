// REQUIRES: z3
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// typedef enum bit [2:0] {E1 = 1, E2 = 2} narrow_e;
// class Active; randc narrow_e e; rand int y; constraint c { e == 5; y == 7; } endclass
// class Held; randc narrow_e e; rand int y; constraint c { e == 5; y == 7; } endclass
// active.y.rand_mode(0); ok = active.randomize();
// held.e.rand_mode(0); ok = held.randomize();
//
// IEEE 1800-2023 18.6.1, 18.8: constraints that contradict each other in every
// mode fail without a search, also when an unrelated variable is disabled. If
// they contradict each other only while e has a value of its type, a disabled e
// fails without a search when it holds such a value.

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-NOT: simulation.random.{{cycle|solve}}
// CHECK: simulation.func private @unit_3(
// CHECK: %[[E1:.*]] = arith.cmpi eq, %[[E:.*]], %c1_i3{{.*}} : i3
// CHECK: %[[E2:.*]] = arith.cmpi eq, %[[E]], %c2_i3{{.*}} : i3
// CHECK: cf.cond_br
// CHECK: ^bb{{[0-9]+}}:
// CHECK: %[[H1:.*]] = arith.cmpi eq, %[[H:.*]], %c1_i3{{.*}} : i3
// CHECK: %[[H2:.*]] = arith.cmpi eq, %[[H]], %c2_i3{{.*}} : i3
// CHECK: %[[MEMBER:.*]] = arith.ori %[[H1]], %[[H2]] : i1
// CHECK: %[[KNOWN:.*]] = arith.ori %[[MEMBER]], %{{.*}} : i1
// CHECK: %[[FAIL:.*]] = arith.andi %{{.*}}, %[[KNOWN]] : i1
// CHECK-NEXT: %false{{.*}} = arith.constant
// CHECK-NEXT: cf.cond_br %[[FAIL]], ^bb{{[0-9]+}}(%false{{.*}} : i1), ^bb
// CHECK: simulation.random.cycle_sample

module attributes {coverage.language_version = 2023 : i32, talos.enum_domains = [{names = ["E1", "E2"], type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["3'b1", "3'b10"]}]} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s8.Active <{bitstream_width = 35 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Active", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Active", node_id = 12 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>, this_variable_path = "top.Active::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.Active::@s47.this}> {
          talos.sv.symbol.class_property @s9.e <{hierarchical_name = "top.Active::e", name = "e", node_id = 13 : i64, rand_mode = 2 : i32, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
          talos.sv.symbol.class_property @s10.y <{hierarchical_name = "top.Active::y", name = "y", node_id = 14 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s11.c <{hierarchical_name = "top.Active::c", name = "c", node_id = 15 : i64, this_variable_path = "top.Active::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s8.Active::@s11.c::@s12.this}> {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 16 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 17 : i64}> {
                talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.Active::e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.Active::@s9.e, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.conversion <{node_id = 21 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 23 : i64}> {
                talos.sv.expression.binary_op <{node_id = 24 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.Active::y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.Active::@s10.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s12.this <{hierarchical_name = "top.Active::c.this", is_compiler_generated, is_const, name = "this", node_id = 27 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> {}
          }
          talos.sv.symbol.variable @s47.this <{hierarchical_name = "top.Active::this", is_compiler_generated, is_const, name = "this", node_id = 115 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> {}
        }
        talos.sv.type.class_type @s25.Held <{bitstream_width = 35 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Held", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Held", node_id = 48 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>, this_variable_path = "top.Held::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.Held::@s48.this}> {
          talos.sv.symbol.class_property @s26.e <{hierarchical_name = "top.Held::e", name = "e", node_id = 49 : i64, rand_mode = 2 : i32, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
          talos.sv.symbol.class_property @s27.y <{hierarchical_name = "top.Held::y", name = "y", node_id = 50 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s28.c <{hierarchical_name = "top.Held::c", name = "c", node_id = 51 : i64, this_variable_path = "top.Held::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s25.Held::@s28.c::@s29.this}> {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 52 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 53 : i64}> {
                talos.sv.expression.binary_op <{node_id = 54 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 55 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.Held::e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s25.Held::@s26.e, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.conversion <{node_id = 57 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd5", is_implicit = true, is_signed = false, zero_extends} {
                    talos.sv.expression.integer_literal <{constant_value = "5", is_declared_unsized = true, node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  }
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 59 : i64}> {
                talos.sv.expression.binary_op <{node_id = 60 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.Held::y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s25.Held::@s27.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 62 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s29.this <{hierarchical_name = "top.Held::c.this", is_compiler_generated, is_const, name = "this", node_id = 63 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> {}
          }
          talos.sv.symbol.variable @s48.this <{hierarchical_name = "top.Held::this", is_compiler_generated, is_const, name = "this", node_id = 116 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> {}
        }
        talos.sv.symbol.variable @s42.active <{hierarchical_name = "top.active", lifetime = 1 : i32, name = "active", node_id = 84 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 85 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s43.held <{hierarchical_name = "top.held", lifetime = 1 : i32, name = "held", node_id = 86 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 87 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s44.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 88 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s45 <{hierarchical_name = "top", node_id = 89 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 90 : i64}> {
            talos.sv.statement.list <{node_id = 91 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 92 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 93 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 94 : i64, referenced_path = "top.Active::y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.Active::@s10.y, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true, member_name = "y"} {
                    talos.sv.expression.named_value <{node_id = 95 : i64, referenced_path = "top.active", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.active, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 96 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 97 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 98 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 99 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s44.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 100 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.active", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s42.active, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s8.Active>}> attributes {is_signed = false} {}
                  }
                }
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s46 <{hierarchical_name = "top", node_id = 102 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 103 : i64}> {
            talos.sv.statement.list <{node_id = 104 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 105 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 106 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 107 : i64, referenced_path = "top.Held::e", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s25.Held::@s26.e, semantic_type = !talos.enum<"top.narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "e"} {
                    talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s43.held, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> attributes {is_signed = false} {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 109 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 110 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 111 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 112 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s44.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 113 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.held", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s43.held, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s25.Held>}> attributes {is_signed = false} {}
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
