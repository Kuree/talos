// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' -o %t.sim.mlir
// RUN: FileCheck %s --check-prefix=PLAN < %t.sim.mlir
// REQUIRES: compiled-sampler

// IEEE 1800-2023 18.4 and 18.4.2: sixteen independent integral array
// cycles share one exact relation. Dynamic constraint and element modes make
// full diagrams large. Bounded compiler preparation must count inner diagram
// products and retain the exact circuit on exhaustion. The SAMP node-count
// header must fit in sixteen bits; the former unbudgeted product exceeded it.
// PLAN: simulation.class.field {{.*}} : !simulation.unpacked_array<0 : 15 x !simulation.string>
// PLAN: simulation.random.cycle_sample
// PLAN-SAME: SAMP\01\00\00\00{{((\\[0-9A-F]{2}|[^"\\]){2})}}\00\00
// PLAN-NOT: simulation.random.cycle_sample
// PLAN: simulation.random.solve_wide
// PLAN-NOT: simulation.random.cycle_sample

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
      talos.sv.type.class_type @s3.C <{bitstream_width = 40 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "C", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "C", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>, this_variable_path = "C::this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s26.this}> {
        talos.sv.symbol.class_property @s4.values <{hierarchical_name = "C::values", name = "values", node_id = 4 : i64, rand_mode = 2 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {
        }
        talos.sv.symbol.class_property @s5.ordinary <{hierarchical_name = "C::ordinary", name = "ordinary", node_id = 5 : i64, rand_mode = 1 : i32, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {
        }
        talos.sv.symbol.constraint_block @s6.bounds <{hierarchical_name = "C::bounds", name = "bounds", node_id = 6 : i64, this_variable_path = "C::bounds.this", this_variable_symbol = @s1.$root::@s2::@s3.C::@s6.bounds::@s8.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 7 : i64}> {
            talos.sv.constraint.foreach <{loop_dimensions = [{has_iterator = true, has_static_range = true, iterator_path = "C::bounds.i", iterator_symbol = @s1.$root::@s2::@s3.C::@s6.bounds::@s7.i, iterator_type = !talos.integral<32, true, false, 31 : 0, int>, left = 0 : i64, right = 15 : i64}], node_id = 8 : i64}> {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "C::values", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.values, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
              }
              talos.sv.constraint.expression <{is_soft = false, node_id = 10 : i64}> {
                talos.sv.expression.binary_op <{node_id = 11 : i64, operator_kind = 16 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.conversion <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                    talos.sv.expression.element_select <{node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "C::values", referenced_symbol = @s1.$root::@s2::@s3.C::@s4.values, semantic_type = !talos.ranged_unpacked_array<0 : 15 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "C::bounds.i", referenced_symbol = @s1.$root::@s2::@s3.C::@s6.bounds::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                      }
                    }
                  }
                  talos.sv.expression.conversion <{node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {folded_constant = "32'd3", is_implicit = true, is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                }
              }
            }
          }
          talos.sv.symbol.variable @s8.this <{hierarchical_name = "C::bounds.this", is_compiler_generated, is_const, name = "this", node_id = 18 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
          }
          talos.sv.symbol.iterator @s7.i <{array_type = !talos.ranged_unpacked_array<0 : 15 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, hierarchical_name = "C::bounds.i", index_method_name = "", is_const, name = "i", node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "C::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 19 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "C::pre_randomize", is_builtin, name = "pre_randomize", node_id = 21 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "C::post_randomize", is_builtin, name = "post_randomize", node_id = 23 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 24 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "C::get_randstate", is_builtin, name = "get_randstate", node_id = 25 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 26 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "C::set_randstate", is_builtin, name = "set_randstate", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 28 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "C::set_randstate.state", name = "state", node_id = 29 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "C::srandom", is_builtin, name = "srandom", node_id = 30 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "C::srandom.seed", name = "seed", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "C::rand_mode", is_builtin, name = "rand_mode", node_id = 33 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 34 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "C::rand_mode.on_ff", name = "on_ff", node_id = 35 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "C::constraint_mode", is_builtin, name = "constraint_mode", node_id = 36 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 37 : i64}> {
          }
          talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "C::constraint_mode.on_ff", name = "on_ff", node_id = 38 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s26.this <{hierarchical_name = "C::this", is_compiler_generated, is_const, name = "this", node_id = 55 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
        }
      }
    }
    talos.sv.symbol.instance @s21.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 39 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s22.top <{hierarchical_name = "top", name = "top", node_id = 40 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.statement_block @s23 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 41 : i64}> {
          talos.sv.symbol.variable @s24.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 42 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 43 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s25 <{hierarchical_name = "top", node_id = 44 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 45 : i64}> {
            talos.sv.statement.list <{node_id = 46 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 47 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s21.top::@s22.top::@s23::@s24.c}> {
              }
              talos.sv.statement.conditional <{check_kind = 0 : i32, condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, has_else = false, node_id = 48 : i64}> {
                talos.sv.expression.unary_op <{node_id = 49 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 50 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s21.top::@s22.top::@s23}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 51 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s21.top::@s22.top::@s23::@s24.c, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.C>}> attributes {is_signed = false} {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 52 : i64}> {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$fatal", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 53 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s21.top::@s22.top::@s23}> attributes {is_signed = false} {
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
