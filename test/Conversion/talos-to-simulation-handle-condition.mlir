// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 12.4 reads a condition as `expression != 0`. A class handle
// has no zero, so the null of 8.4 stands in for it rather than the handle
// being flattened to a packed value.

module {
  talos.sv.symbol.definition @s0.handle_condition <{definition_kind = 0 : i32, hierarchical_name = "handle_condition", name = "handle_condition", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.C <{bitstream_width = 0 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s20.this}> {
        talos.sv.symbol.subroutine @s4.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 4 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 5 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s5.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 7 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s6.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 8 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 9 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s7.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 11 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s8.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 12 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 13 : i64}> {
          }
          talos.sv.symbol.formal_argument @s9.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 14 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s10.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 15 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 16 : i64}> {
          }
          talos.sv.symbol.formal_argument @s11.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s12.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
          talos.sv.symbol.formal_argument @s13.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 20 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s14.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
          }
          talos.sv.symbol.formal_argument @s15.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 23 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s20.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 35 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s16.handle_condition <{hierarchical_name = "handle_condition", is_uninstantiated = false, name = "handle_condition", node_id = 24 : i64, referenced_path = "handle_condition", referenced_symbol = @s0.handle_condition}> {
      talos.sv.symbol.instance_body @s17.handle_condition <{hierarchical_name = "handle_condition", name = "handle_condition", node_id = 25 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s18.c <{hierarchical_name = "handle_condition.c", lifetime = 1 : i32, name = "c", node_id = 26 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
        talos.sv.symbol.procedural_block @s19 <{hierarchical_name = "handle_condition", node_id = 27 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 28 : i64}> {
            talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 29 : i64}> {
              talos.sv.expression.unary_op <{node_id = 30 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "handle_condition.c", referenced_symbol = @s1.$root::@s16.handle_condition::@s17.handle_condition::@s18.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 32 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 33 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.handle_condition", system_scope_path = "handle_condition", system_scope_symbol = @s1.$root::@s16.handle_condition::@s17.handle_condition}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "null", node_id = 34 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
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

// CHECK-LABEL: simulation.func private @unit_0
// CHECK: %[[NULL:.*]] = simulation.class.null
// CHECK: simulation.class.id %[[NULL]]
