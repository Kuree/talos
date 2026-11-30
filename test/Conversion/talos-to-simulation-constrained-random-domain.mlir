// RUN: %if z3 %{ talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=DOMAIN %}

// A Z3-proven power-of-two domain is folded without modulo bias into the
// generated proposal. Z3 also proves that the proposal implies the hard
// formula, so the all-enabled path commits directly. A cold masked fallback is
// retained for property-specific rand_mode changes made at runtime.
// DOMAIN-LABEL: simulation.func private @unit_1
// DOMAIN: %[[RAW:.*]] = arith.andi {{.*}}, {{.*}} : i64
// DOMAIN: simulation.managed.store
// DOMAIN: %[[LOW:.*]] = arith.andi %[[COUNTER:.*]], {{.*}} : i64
// DOMAIN: %[[VALUE:.*]] = arith.addi %[[LOW]], {{.*}} : i64
// DOMAIN: %[[REST:.*]] = arith.andi %[[COUNTER]], {{.*}} : i64
// DOMAIN: %[[ASSIGNMENT:.*]] = arith.ori %[[REST]], %[[VALUE]] : i64
// DOMAIN: simulation.random.solve {{.*}} mutable
// DOMAIN: arith.trunci {{.*}} : i64 to i4
// DOMAIN: simulation.managed.store

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 4 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s24.this}> {
        talos.sv.symbol.class_property @s4.value <{hierarchical_name = "C::value", name = "value", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.constraint_block @s5.fixed <{hierarchical_name = "C::fixed", name = "fixed", node_id = 5 : i64, this_variable_path = "C::fixed.this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s5.fixed::@s6.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 6 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 7 : i64}> {
              talos.sv.expression.binary_op <{node_id = 8 : i64, operator_kind = 13 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
                talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "C::value", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.value, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
                talos.sv.expression.integer_literal <{constant_value = "8", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
                }
              }
            }
          }
          talos.sv.symbol.variable @s6.this <{hierarchical_name = "C::fixed.this", is_compiler_generated, is_const, name = "this", node_id = 11 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
        }
        talos.sv.symbol.subroutine @s7.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 12 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 13 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 14 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 15 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s9.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 16 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 20 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 21 : i64}> {
          }
          talos.sv.symbol.formal_argument @s12.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 22 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s13.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 24 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s15.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 26 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 27 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 28 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s17.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 29 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 30 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 31 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s24.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 43 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s19.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 32 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s20.top <{hierarchical_name = "top", name = "top", node_id = 33 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s21.object <{hierarchical_name = "top.object", lifetime = 1 : i32, name = "object", node_id = 34 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          talos.sv.expression.new_class <{is_super_class = false, node_id = 35 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
        }
        talos.sv.symbol.variable @s22.result <{hierarchical_name = "top.result", lifetime = 1 : i32, name = "result", node_id = 36 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.procedural_block @s23 <{hierarchical_name = "top", node_id = 37 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.result", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s22.result, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
              }
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 41 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s19.top::@s20.top}> {
                talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.object", referenced_symbol = @s1.$root::@s19.top::@s20.top::@s21.object, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
                }
              }
            }
          }
        }
      }
    }
  }
}
