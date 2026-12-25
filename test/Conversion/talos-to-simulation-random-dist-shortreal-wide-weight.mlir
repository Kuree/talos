// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -verify-diagnostics -o /dev/null

// An item with the weight 0 is not meant to occur, so it gets no warning that
// no shortreal has its value, also where the weight is wider than 64 bits (IEEE
// 1800-2023 18.5.3).
//
//   module top;
//     class C;
//       rand shortreal s;
//       constraint c { s dist {0.1 := 96'd0, 0.5 := 1}; }
//     endclass
//     C c;
//     int ok;
//     initial ok = c.randomize();
//   endmodule

!int = !talos.integral<32, true, false, 31 : 0, int>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!logic = !talos.integral<1, false, true, 0 : 0, logic>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>, this_variable_path = "top.C::this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s24.this}> {
          talos.sv.symbol.class_property @s6.s <{hierarchical_name = "top.C::s", name = "s", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.shortreal}> {
          }
          talos.sv.symbol.constraint_block @s7.c <{hierarchical_name = "top.C::c", name = "c", node_id = 7 : i64, this_variable_path = "top.C::c.this", this_variable_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s7.c::@s8.this}> {
            talos.sv.constraint.list <{item_count = 1 : i64, node_id = 8 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 9 : i64}> {
                talos.sv.expression.dist <{default_weight_kind = 0 : i64, has_default_weight = false, item_count = 2 : i64, item_has_weight = array<i64: 1, 1>, item_weight_kinds = array<i64: 0, 0>, node_id = 10 : i64, semantic_type = !logic}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 11 : i64, semantic_type = !talos.real}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.C::s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.s, semantic_type = !talos.shortreal}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.real_literal <{constant_value = "0.10000000000000001", node_id = 13 : i64, semantic_type = !talos.real}> attributes {is_signed = false, real_literal_spelling = "0.1"} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "96'h0", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<95 : 0 x !bit>}> attributes {is_signed = false} {
                  }
                  talos.sv.expression.real_literal <{constant_value = "0.5", node_id = 15 : i64, semantic_type = !talos.real}> attributes {is_signed = false, real_literal_spelling = "0.5"} {
                  }
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 16 : i64, semantic_type = !int}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.symbol.variable @s8.this <{hierarchical_name = "top.C::c.this", is_compiler_generated, is_const, name = "this", node_id = 17 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 46 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          }
        }
        talos.sv.symbol.variable @s21.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 38 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
        }
        talos.sv.symbol.variable @s22.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 39 : i64, semantic_type = !int}> {
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 40 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 42 : i64, semantic_type = !int}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.ok, semantic_type = !int}> attributes {is_signed = true} {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 44 : i64, semantic_type = !int, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s21.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}
