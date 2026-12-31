// REQUIRES: z3
// RUN: talos-opt %s -verify-diagnostics '--lower-talos-to-sim=opt-level=0' -o /dev/null
// RUN: talos-opt %s -verify-diagnostics --mlir-disable-threading '--lower-talos-to-sim=opt-level=3' -o /dev/null

// IEEE 1800-2023 18.6.1: calls that can meet objects of several classes share
// a function for each class that solves its constraints. Each call whose every
// class has constraints that contradict each other gets the warning; the calls
// on Fine get none.

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.Base <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Base", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Base", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>, this_variable_path = "top.Base::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.Base::@s56.this}> {
          talos.sv.symbol.class_property @s6.x <{hierarchical_name = "top.Base::x", name = "x", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s7.c <{hierarchical_name = "top.Base::c", name = "c", node_id = 7 : i64, this_variable_path = "top.Base::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.Base::@s7.c::@s8.this}> {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                talos.sv.expression.binary_op <{node_id = 10 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.Base::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Base::@s6.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 13 : i64}> {
                talos.sv.expression.binary_op <{node_id = 14 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.Base::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.Base::@s6.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s8.this <{hierarchical_name = "top.Base::c.this", is_compiler_generated, is_const, name = "this", node_id = 17 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> {}
          }
          talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "top.Base::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 19 : i64}> {}
          }
          talos.sv.symbol.variable @s56.this <{hierarchical_name = "top.Base::this", is_compiler_generated, is_const, name = "this", node_id = 119 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> {}
        }
        talos.sv.type.class_type @s21.Child <{base_class = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>, bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Child", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Child", node_id = 38 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s21.Child>, this_variable_path = "top.Child::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s21.Child::@s57.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.top::@s4.top::@s5.Base, node_id = 39 : i64}> {}
          talos.sv.symbol.transparent_member @s22.c <{hierarchical_name = "top.Child::c", name = "c", node_id = 40 : i64}> {}
          talos.sv.symbol.transparent_member @s23.x <{hierarchical_name = "top.Child::x", name = "x", node_id = 41 : i64}> {}
          talos.sv.symbol.variable @s57.this <{hierarchical_name = "top.Child::this", is_compiler_generated, is_const, name = "this", node_id = 120 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s21.Child>}> {}
        }
        talos.sv.type.class_type @s36.Fine <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.Fine", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Fine", node_id = 62 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>, this_variable_path = "top.Fine::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s36.Fine::@s58.this}> {
          talos.sv.symbol.class_property @s37.x <{hierarchical_name = "top.Fine::x", name = "x", node_id = 63 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
          talos.sv.symbol.constraint_block @s38.c <{hierarchical_name = "top.Fine::c", name = "c", node_id = 64 : i64, this_variable_path = "top.Fine::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s36.Fine::@s38.c::@s39.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 65 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 66 : i64}> {
                talos.sv.expression.binary_op <{node_id = 67 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 68 : i64, referenced_path = "top.Fine::x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s36.Fine::@s37.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 69 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
              }
            }
            talos.sv.symbol.variable @s39.this <{hierarchical_name = "top.Fine::c.this", is_compiler_generated, is_const, name = "this", node_id = 70 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> {}
          }
          talos.sv.symbol.variable @s58.this <{hierarchical_name = "top.Fine::this", is_compiler_generated, is_const, name = "this", node_id = 121 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> {}
        }
        talos.sv.symbol.variable @s52.item <{hierarchical_name = "top.item", lifetime = 1 : i32, name = "item", node_id = 91 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 92 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s53.fine <{hierarchical_name = "top.fine", lifetime = 1 : i32, name = "fine", node_id = 93 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 94 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> attributes {is_signed = false} {}
        }
        talos.sv.symbol.variable @s54.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 95 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.procedural_block @s55 <{hierarchical_name = "top", node_id = 96 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 97 : i64}> {
            talos.sv.statement.list <{node_id = 98 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 99 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s54.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 102 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.item", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s52.item, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 104 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 105 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 106 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s54.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  // expected-warning @below {{these constraints cannot all hold}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 107 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 108 : i64, referenced_path = "top.item", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s52.item, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.Base>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 109 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 110 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 111 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s54.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 112 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 113 : i64, referenced_path = "top.fine", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s53.fine, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> attributes {is_signed = false} {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 114 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 115 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 116 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s54.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 117 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 118 : i64, referenced_path = "top.fine", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s53.fine, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s36.Fine>}> attributes {is_signed = false} {}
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
