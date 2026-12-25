// REQUIRES: compiled-sampler
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -verify-diagnostics -o /dev/null

// The items of a distribution compare as reals, so 0.1 is no value of a shortreal
// (IEEE 1800-2023 11.3.1, 18.5.3). Such an item gets one warning, however many calls
// use the constraint. One with the weight 0 is not meant to occur, so it gets none.
//
//   module top;
//     class C; rand shortreal s, t; constraint c { s dist {0.1 := 5, 0.5 := 1, 0.3 := 0}; t dist {0.5 := 1, [0.1:0.10000000001] :/ 5}; } endclass
//     C c = new; int ok;
//     initial begin ok = c.randomize(); ok = c.randomize(); end
//   endmodule

!t0 = !talos.integral<32, true, false, 31 : 0, int>
!t1 = !talos.integral<1, false, true, 0 : 0, logic>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.type.class_type @s5.C <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "top.C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 5 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.symbol.class_property @s6.s <{hierarchical_name = "top.C::s", name = "s", node_id = 6 : i64, rand_mode = 1 : i32, semantic_type = !talos.shortreal}> {}
          talos.sv.symbol.class_property @s7.t <{hierarchical_name = "top.C::t", name = "t", node_id = 7 : i64, rand_mode = 1 : i32, semantic_type = !talos.shortreal}> {}
          talos.sv.symbol.constraint_block @s8.c <{hierarchical_name = "top.C::c", name = "c", node_id = 8 : i64}> {
            talos.sv.constraint.list <{item_count = 2 : i64, node_id = 9 : i64}> {
              talos.sv.constraint.expression <{is_soft = false, node_id = 10 : i64}> {
                talos.sv.expression.dist <{default_weight_kind = 0 : i64, has_default_weight = false, item_count = 3 : i64, item_has_weight = array<i64: 1, 1, 1>, item_weight_kinds = array<i64: 0, 0, 0>, node_id = 11 : i64, semantic_type = !t1}> {
                  talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.real}> {
                    talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.C::s", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s6.s, semantic_type = !talos.shortreal}> {}
                  }
                  // expected-warning @+1 {{the item 0.1 of the distribution never occurs, as no shortreal value equals the real value 0.1; shortreal'(0.1) is the nearest one}}
                  talos.sv.expression.real_literal <{constant_value = "0.10000000000000001", node_id = 14 : i64, semantic_type = !talos.real}> {}
                  talos.sv.expression.integer_literal <{constant_value = "5", node_id = 15 : i64, semantic_type = !t0}> {}
                  talos.sv.expression.real_literal <{constant_value = "0.5", node_id = 16 : i64, semantic_type = !talos.real}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 17 : i64, semantic_type = !t0}> {}
                  talos.sv.expression.real_literal <{constant_value = "0.29999999999999999", node_id = 100 : i64, semantic_type = !talos.real}> {}
                  talos.sv.expression.integer_literal <{constant_value = "0", node_id = 101 : i64, semantic_type = !t0}> {}
                }
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 18 : i64}> {
                talos.sv.expression.dist <{default_weight_kind = 0 : i64, has_default_weight = false, item_count = 2 : i64, item_has_weight = array<i64: 1, 1>, item_weight_kinds = array<i64: 0, 1>, node_id = 19 : i64, semantic_type = !t1}> {
                  talos.sv.expression.conversion <{node_id = 20 : i64, semantic_type = !talos.real}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.C::t", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.C::@s7.t, semantic_type = !talos.shortreal}> {}
                  }
                  talos.sv.expression.real_literal <{constant_value = "0.5", node_id = 22 : i64, semantic_type = !talos.real}> {}
                  talos.sv.expression.integer_literal <{constant_value = "1", node_id = 23 : i64, semantic_type = !t0}> {}
                  // expected-warning @+1 {{this item of the distribution never occurs, as no shortreal value is from 0.1 to 0.10000000001}}
                  talos.sv.expression.value_range <{node_id = 24 : i64, range_kind = 0 : i32, semantic_type = !talos.void}> {
                    talos.sv.expression.real_literal <{constant_value = "0.10000000000000001", node_id = 25 : i64, semantic_type = !talos.real}> {}
                    talos.sv.expression.real_literal <{constant_value = "0.10000000001000001", node_id = 26 : i64, semantic_type = !talos.real}> {}
                  }
                  talos.sv.expression.integer_literal <{constant_value = "5", node_id = 27 : i64, semantic_type = !t0}> {}
                }
              }
            }
            talos.sv.symbol.variable @s9.this <{hierarchical_name = "top.C::c.this", is_compiler_generated, is_const, name = "this", node_id = 28 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
          }
          talos.sv.symbol.variable @s25.this <{hierarchical_name = "top.C::this", is_compiler_generated, is_const, name = "this", node_id = 65 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s22.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 49 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 50 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
        }
        talos.sv.symbol.variable @s23.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 51 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s24 <{hierarchical_name = "top", node_id = 52 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 53 : i64}> {
            talos.sv.statement.list <{node_id = 54 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 55 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 56 : i64, semantic_type = !t0}> {
                  talos.sv.expression.named_value <{node_id = 57 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.ok, semantic_type = !t0}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 58 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 60 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !t0}> {
                  talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s23.ok, semantic_type = !t0}> {}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 63 : i64, semantic_type = !t0, subroutine_kind = 0 : i32}> {
                    talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s22.c, semantic_type = !talos.class_handle<@s1.$root::@s4.top::@s5.C>}> {}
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
