// REQUIRES: z3
// RUN: talos-opt %s --split-input-file -verify-diagnostics '--lower-talos-to-sim=opt-level=0' -o /dev/null

// Split 1 (IEEE 1800-2023 18.9): constraint_mode(0) on Controlled::c1
// suppresses the unsatisfiable warning on Controlled::randomize(), while an
// unrelated class Plain using the same block names (c1, c2) still warns.

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.type.class_type @s3.Controlled <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "Controlled", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Controlled", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>, this_variable_path = "Controlled::this", this_variable_symbol = @s1.$root::@s2::@s3.Controlled::@s46.this}> {
        talos.sv.symbol.class_property @s4.x <{hierarchical_name = "Controlled::x", name = "x", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.constraint_block @s5.c1 <{hierarchical_name = "Controlled::c1", name = "c1", node_id = 5 : i64, this_variable_path = "Controlled::c1.this", this_variable_symbol = @s1.$root::@s2::@s3.Controlled::@s5.c1::@s6.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 6 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 7 : i64}> {
              talos.sv.expression.binary_op <{node_id = 8 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "Controlled::x", referenced_symbol = @s1.$root::@s2::@s3.Controlled::@s4.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 10 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s6.this <{hierarchical_name = "Controlled::c1.this", is_compiler_generated, is_const, name = "this", node_id = 11 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> {
          }
        }
        talos.sv.symbol.constraint_block @s7.c2 <{hierarchical_name = "Controlled::c2", name = "c2", node_id = 12 : i64, this_variable_path = "Controlled::c2.this", this_variable_symbol = @s1.$root::@s2::@s3.Controlled::@s7.c2::@s8.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 13 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 14 : i64}> {
              talos.sv.expression.binary_op <{node_id = 15 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "Controlled::x", referenced_symbol = @s1.$root::@s2::@s3.Controlled::@s4.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s8.this <{hierarchical_name = "Controlled::c2.this", is_compiler_generated, is_const, name = "this", node_id = 18 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> {
          }
        }
        talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "Controlled::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 19 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 20 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "Controlled::pre_randomize", is_builtin, name = "pre_randomize", node_id = 21 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 22 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "Controlled::post_randomize", is_builtin, name = "post_randomize", node_id = 23 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 24 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "Controlled::get_randstate", is_builtin, name = "get_randstate", node_id = 25 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 26 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "Controlled::set_randstate", is_builtin, name = "set_randstate", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 28 : i64}> {
          }
          talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "Controlled::set_randstate.state", name = "state", node_id = 29 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "Controlled::srandom", is_builtin, name = "srandom", node_id = 30 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 31 : i64}> {
          }
          talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "Controlled::srandom.seed", name = "seed", node_id = 32 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "Controlled::rand_mode", is_builtin, name = "rand_mode", node_id = 33 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 34 : i64}> {
          }
          talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "Controlled::rand_mode.on_ff", name = "on_ff", node_id = 35 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "Controlled::constraint_mode", is_builtin, name = "constraint_mode", node_id = 36 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 37 : i64}> {
          }
          talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "Controlled::constraint_mode.on_ff", name = "on_ff", node_id = 38 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s46.this <{hierarchical_name = "Controlled::this", is_compiler_generated, is_const, name = "this", node_id = 104 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> {
        }
      }
      talos.sv.type.class_type @s21.Plain <{bitstream_width = 32 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "Plain", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Plain", node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>, this_variable_path = "Plain::this", this_variable_symbol = @s1.$root::@s2::@s21.Plain::@s47.this}> {
        talos.sv.symbol.class_property @s22.x <{hierarchical_name = "Plain::x", name = "x", node_id = 40 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.constraint_block @s23.c1 <{hierarchical_name = "Plain::c1", name = "c1", node_id = 41 : i64, this_variable_path = "Plain::c1.this", this_variable_symbol = @s1.$root::@s2::@s21.Plain::@s23.c1::@s24.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 42 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 43 : i64}> {
              talos.sv.expression.binary_op <{node_id = 44 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "Plain::x", referenced_symbol = @s1.$root::@s2::@s21.Plain::@s22.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 46 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "Plain::c1.this", is_compiler_generated, is_const, name = "this", node_id = 47 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> {
          }
        }
        talos.sv.symbol.constraint_block @s25.c2 <{hierarchical_name = "Plain::c2", name = "c2", node_id = 48 : i64, this_variable_path = "Plain::c2.this", this_variable_symbol = @s1.$root::@s2::@s21.Plain::@s25.c2::@s26.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 49 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 50 : i64}> {
              talos.sv.expression.binary_op <{node_id = 51 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "Plain::x", referenced_symbol = @s1.$root::@s2::@s21.Plain::@s22.x, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s26.this <{hierarchical_name = "Plain::c2.this", is_compiler_generated, is_const, name = "this", node_id = 54 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> {
          }
        }
        talos.sv.symbol.subroutine @s27.randomize <{hierarchical_name = "Plain::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 55 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 56 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s28.pre_randomize <{hierarchical_name = "Plain::pre_randomize", is_builtin, name = "pre_randomize", node_id = 57 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 58 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s29.post_randomize <{hierarchical_name = "Plain::post_randomize", is_builtin, name = "post_randomize", node_id = 59 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 60 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s30.get_randstate <{hierarchical_name = "Plain::get_randstate", is_builtin, name = "get_randstate", node_id = 61 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 62 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s31.set_randstate <{hierarchical_name = "Plain::set_randstate", is_builtin, name = "set_randstate", node_id = 63 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 64 : i64}> {
          }
          talos.sv.symbol.formal_argument @s32.state <{direction = 0 : i32, hierarchical_name = "Plain::set_randstate.state", name = "state", node_id = 65 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s33.srandom <{hierarchical_name = "Plain::srandom", is_builtin, name = "srandom", node_id = 66 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 67 : i64}> {
          }
          talos.sv.symbol.formal_argument @s34.seed <{direction = 0 : i32, hierarchical_name = "Plain::srandom.seed", name = "seed", node_id = 68 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s35.rand_mode <{hierarchical_name = "Plain::rand_mode", is_builtin, name = "rand_mode", node_id = 69 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 70 : i64}> {
          }
          talos.sv.symbol.formal_argument @s36.on_ff <{direction = 0 : i32, hierarchical_name = "Plain::rand_mode.on_ff", name = "on_ff", node_id = 71 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s37.constraint_mode <{hierarchical_name = "Plain::constraint_mode", is_builtin, name = "constraint_mode", node_id = 72 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 73 : i64}> {
          }
          talos.sv.symbol.formal_argument @s38.on_ff <{direction = 0 : i32, hierarchical_name = "Plain::constraint_mode.on_ff", name = "on_ff", node_id = 74 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s47.this <{hierarchical_name = "Plain::this", is_compiler_generated, is_const, name = "this", node_id = 105 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> {
        }
      }
    }
    talos.sv.symbol.instance @s39.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 75 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s40.top <{hierarchical_name = "top", name = "top", node_id = 76 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.statement_block @s41 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 77 : i64}> {
          talos.sv.symbol.variable @s42.a <{hierarchical_name = "top.a", name = "a", node_id = 78 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 79 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s43.b <{hierarchical_name = "top.b", name = "b", node_id = 80 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 81 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s44.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 82 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s45 <{hierarchical_name = "top", node_id = 83 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s39.top::@s40.top::@s41, node_id = 84 : i64}> {
            talos.sv.statement.list <{node_id = 85 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 86 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s42.a}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 87 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s43.b}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 88 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s44.ok}> {
              }
              talos.sv.statement.expression_statement <{node_id = 89 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "constraint_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 90 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s39.top::@s40.top::@s41}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 91 : i64, referenced_path = "Controlled::c1", referenced_symbol = @s1.$root::@s2::@s3.Controlled::@s5.c1, semantic_type = !talos.void}> attributes {is_signed = false, member_name = "c1"} {
                    talos.sv.expression.named_value <{node_id = 92 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s42.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 93 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 94 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 95 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 96 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s44.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 97 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s39.top::@s40.top::@s41}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 98 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s42.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.Controlled>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 99 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 100 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 101 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s44.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  // expected-warning @below {{randomize hard constraints are statically unsatisfiable (z3-}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 102 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s39.top::@s40.top::@s41}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 103 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s39.top::@s40.top::@s41::@s43.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s21.Plain>}> attributes {is_signed = false} {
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
}


// -----

// Split 2 (IEEE 1800-2023 18.8): rand_mode(0) on narrow, >64-bit, and >128-bit
// enum properties suppresses the nonmember-domain warning on EnumOff, while a
// read-only rand_mode() query on EnumFixed keeps the warning.

module attributes {coverage.language_version = 2023 : i32, talos.enum_domains = [{names = ["E1", "E2"], type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["3'b1", "3'b10"]}, {names = ["W1", "W2"], type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["65'h1", "65'h2"]}, {names = ["X1", "X2"], type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>, values = ["130'h1", "130'h2"]}]} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
      talos.sv.symbol.enum_value @s3.E1 <{constant_value = "3'b1", hierarchical_name = "narrow_e.E1", name = "E1", node_id = 3 : i64, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 0 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "3'b1", node_id = 4 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.symbol.enum_value @s4.E2 <{constant_value = "3'b10", hierarchical_name = "narrow_e.E2", name = "E2", node_id = 5 : i64, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 0 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "3'b10", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.type.type_alias @s5.narrow_e <{hierarchical_name = "narrow_e", name = "narrow_e", node_id = 7 : i64, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
      }
      talos.sv.symbol.enum_value @s6.W1 <{constant_value = "65'h1", hierarchical_name = "wide65_e.W1", name = "W1", node_id = 8 : i64, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 1 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "65'h1", node_id = 9 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.symbol.enum_value @s7.W2 <{constant_value = "65'h2", hierarchical_name = "wide65_e.W2", name = "W2", node_id = 10 : i64, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 1 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "65'h2", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.type.type_alias @s8.wide65_e <{hierarchical_name = "wide65_e", name = "wide65_e", node_id = 12 : i64, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s8.wide65_e], path = array<i64>}]} {
      }
      talos.sv.symbol.enum_value @s9.X1 <{constant_value = "130'h1", hierarchical_name = "wide130_e.X1", name = "X1", node_id = 13 : i64, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 2 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "130'h1", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.symbol.enum_value @s10.X2 <{constant_value = "130'h2", hierarchical_name = "wide130_e.X2", name = "X2", node_id = 15 : i64, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 2 : i64} {
        talos.sv.expression.integer_literal <{constant_value = "130'h2", node_id = 16 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
        }
      }
      talos.sv.type.type_alias @s11.wide130_e <{hierarchical_name = "wide130_e", name = "wide130_e", node_id = 17 : i64, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s11.wide130_e], path = array<i64>}]} {
      }
      talos.sv.type.class_type @s12.EnumOff <{bitstream_width = 198 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "EnumOff", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "EnumOff", node_id = 18 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>, this_variable_path = "EnumOff::this", this_variable_symbol = @s1.$root::@s2::@s12.EnumOff::@s55.this}> {
        talos.sv.symbol.class_property @s13.e <{hierarchical_name = "EnumOff::e", name = "e", node_id = 19 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
        }
        talos.sv.symbol.class_property @s14.w65 <{hierarchical_name = "EnumOff::w65", name = "w65", node_id = 20 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s8.wide65_e], path = array<i64>}]} {
        }
        talos.sv.symbol.class_property @s15.w130 <{hierarchical_name = "EnumOff::w130", name = "w130", node_id = 21 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s11.wide130_e], path = array<i64>}]} {
        }
        talos.sv.symbol.constraint_block @s16.c <{hierarchical_name = "EnumOff::c", name = "c", node_id = 22 : i64, this_variable_path = "EnumOff::c.this", this_variable_symbol = @s1.$root::@s2::@s12.EnumOff::@s16.c::@s17.this}> {
          talos.sv.constraint.list <{item_count = 3 : i64, node_id = 23 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 24 : i64}> {
              talos.sv.expression.binary_op <{node_id = 25 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{node_id = 26 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "EnumOff::e", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s13.e, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "3'b101", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 29 : i64}> {
              talos.sv.expression.binary_op <{node_id = 30 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{node_id = 31 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "EnumOff::w65", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s14.w65, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s8.wide65_e], path = array<i64>}]} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "65'h7", node_id = 33 : i64, semantic_type = !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
            talos.sv.constraint.expression <{is_soft = false, node_id = 34 : i64}> {
              talos.sv.expression.binary_op <{node_id = 35 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "EnumOff::w130", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s15.w130, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s11.wide130_e], path = array<i64>}]} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "130'h9", node_id = 38 : i64, semantic_type = !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s17.this <{hierarchical_name = "EnumOff::c.this", is_compiler_generated, is_const, name = "this", node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> {
          }
        }
        talos.sv.symbol.subroutine @s18.randomize <{hierarchical_name = "EnumOff::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 40 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 41 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s19.pre_randomize <{hierarchical_name = "EnumOff::pre_randomize", is_builtin, name = "pre_randomize", node_id = 42 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 43 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s20.post_randomize <{hierarchical_name = "EnumOff::post_randomize", is_builtin, name = "post_randomize", node_id = 44 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 45 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s21.get_randstate <{hierarchical_name = "EnumOff::get_randstate", is_builtin, name = "get_randstate", node_id = 46 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 47 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s22.set_randstate <{hierarchical_name = "EnumOff::set_randstate", is_builtin, name = "set_randstate", node_id = 48 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 49 : i64}> {
          }
          talos.sv.symbol.formal_argument @s23.state <{direction = 0 : i32, hierarchical_name = "EnumOff::set_randstate.state", name = "state", node_id = 50 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s24.srandom <{hierarchical_name = "EnumOff::srandom", is_builtin, name = "srandom", node_id = 51 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 52 : i64}> {
          }
          talos.sv.symbol.formal_argument @s25.seed <{direction = 0 : i32, hierarchical_name = "EnumOff::srandom.seed", name = "seed", node_id = 53 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s26.rand_mode <{hierarchical_name = "EnumOff::rand_mode", is_builtin, name = "rand_mode", node_id = 54 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 55 : i64}> {
          }
          talos.sv.symbol.formal_argument @s27.on_ff <{direction = 0 : i32, hierarchical_name = "EnumOff::rand_mode.on_ff", name = "on_ff", node_id = 56 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s28.constraint_mode <{hierarchical_name = "EnumOff::constraint_mode", is_builtin, name = "constraint_mode", node_id = 57 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 58 : i64}> {
          }
          talos.sv.symbol.formal_argument @s29.on_ff <{direction = 0 : i32, hierarchical_name = "EnumOff::constraint_mode.on_ff", name = "on_ff", node_id = 59 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s55.this <{hierarchical_name = "EnumOff::this", is_compiler_generated, is_const, name = "this", node_id = 138 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> {
        }
      }
      talos.sv.type.class_type @s30.EnumFixed <{bitstream_width = 3 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "EnumFixed", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "EnumFixed", node_id = 60 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>, this_variable_path = "EnumFixed::this", this_variable_symbol = @s1.$root::@s2::@s30.EnumFixed::@s54.this}> {
        talos.sv.symbol.class_property @s31.e <{hierarchical_name = "EnumFixed::e", name = "e", node_id = 61 : i64, rand_mode = 1 : i32, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
        }
        talos.sv.symbol.constraint_block @s32.c <{hierarchical_name = "EnumFixed::c", name = "c", node_id = 62 : i64, this_variable_path = "EnumFixed::c.this", this_variable_symbol = @s1.$root::@s2::@s30.EnumFixed::@s32.c::@s33.this}> {
          talos.sv.constraint.list <{item_count = 1 : i64, node_id = 63 : i64}> {
            talos.sv.constraint.expression <{is_soft = false, node_id = 64 : i64}> {
              talos.sv.expression.binary_op <{node_id = 65 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.conversion <{node_id = 66 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_implicit = true, is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 67 : i64, referenced_path = "EnumFixed::e", referenced_symbol = @s1.$root::@s2::@s30.EnumFixed::@s31.e, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
                  }
                }
                talos.sv.expression.integer_literal <{constant_value = "3'b101", node_id = 68 : i64, semantic_type = !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.variable @s33.this <{hierarchical_name = "EnumFixed::c.this", is_compiler_generated, is_const, name = "this", node_id = 69 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> {
          }
        }
        talos.sv.symbol.subroutine @s34.randomize <{hierarchical_name = "EnumFixed::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 70 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 71 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s35.pre_randomize <{hierarchical_name = "EnumFixed::pre_randomize", is_builtin, name = "pre_randomize", node_id = 72 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 73 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s36.post_randomize <{hierarchical_name = "EnumFixed::post_randomize", is_builtin, name = "post_randomize", node_id = 74 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 75 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s37.get_randstate <{hierarchical_name = "EnumFixed::get_randstate", is_builtin, name = "get_randstate", node_id = 76 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 77 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s38.set_randstate <{hierarchical_name = "EnumFixed::set_randstate", is_builtin, name = "set_randstate", node_id = 78 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 79 : i64}> {
          }
          talos.sv.symbol.formal_argument @s39.state <{direction = 0 : i32, hierarchical_name = "EnumFixed::set_randstate.state", name = "state", node_id = 80 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s40.srandom <{hierarchical_name = "EnumFixed::srandom", is_builtin, name = "srandom", node_id = 81 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 82 : i64}> {
          }
          talos.sv.symbol.formal_argument @s41.seed <{direction = 0 : i32, hierarchical_name = "EnumFixed::srandom.seed", name = "seed", node_id = 83 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s42.rand_mode <{hierarchical_name = "EnumFixed::rand_mode", is_builtin, name = "rand_mode", node_id = 84 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 85 : i64}> {
          }
          talos.sv.symbol.formal_argument @s43.on_ff <{direction = 0 : i32, hierarchical_name = "EnumFixed::rand_mode.on_ff", name = "on_ff", node_id = 86 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s44.constraint_mode <{hierarchical_name = "EnumFixed::constraint_mode", is_builtin, name = "constraint_mode", node_id = 87 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 88 : i64}> {
          }
          talos.sv.symbol.formal_argument @s45.on_ff <{direction = 0 : i32, hierarchical_name = "EnumFixed::constraint_mode.on_ff", name = "on_ff", node_id = 89 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s54.this <{hierarchical_name = "EnumFixed::this", is_compiler_generated, is_const, name = "this", node_id = 137 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> {
        }
      }
    }
    talos.sv.symbol.instance @s46.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 90 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s47.top <{hierarchical_name = "top", name = "top", node_id = 91 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.statement_block @s48 <{block_kind = 0 : i32, hierarchical_name = "top", node_id = 92 : i64}> {
          talos.sv.symbol.variable @s49.a <{hierarchical_name = "top.a", name = "a", node_id = 93 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 94 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s50.b <{hierarchical_name = "top.b", name = "b", node_id = 95 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> {
            talos.sv.expression.new_class <{is_super_class = false, node_id = 96 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.variable @s51.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 97 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
          talos.sv.symbol.variable @s52.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 98 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.procedural_block @s53 <{hierarchical_name = "top", node_id = 99 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_symbol = @s1.$root::@s46.top::@s47.top::@s48, node_id = 100 : i64}> {
            talos.sv.statement.list <{node_id = 101 : i64}> {
              talos.sv.statement.variable_declaration <{node_id = 102 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s49.a}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 103 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s50.b}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 104 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s51.ok}> {
              }
              talos.sv.statement.variable_declaration <{node_id = 105 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s52.q}> {
              }
              talos.sv.statement.expression_statement <{node_id = 106 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 107 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 108 : i64, referenced_path = "EnumOff::e", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s13.e, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "e", vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 109 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s49.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 110 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 111 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 112 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 113 : i64, referenced_path = "EnumOff::w65", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s14.w65, semantic_type = !talos.enum<"wide65_e", !talos.ranged_packed_array<64 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "w65", vpi_source_type_identity = 1 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s8.wide65_e], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 114 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s49.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 115 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 116 : i64}> {
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 117 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = false} {
                  talos.sv.expression.member_access <{node_id = 118 : i64, referenced_path = "EnumOff::w130", referenced_symbol = @s1.$root::@s2::@s12.EnumOff::@s15.w130, semantic_type = !talos.enum<"wide130_e", !talos.ranged_packed_array<129 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "w130", vpi_source_type_identity = 2 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s11.wide130_e], path = array<i64>}]} {
                    talos.sv.expression.named_value <{node_id = 119 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s49.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> attributes {is_signed = false} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 120 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 121 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 122 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 123 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s51.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 124 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 125 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s49.a, semantic_type = !talos.class_handle<@s1.$root::@s2::@s12.EnumOff>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 126 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 127 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 128 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s52.q, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "rand_mode", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 129 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = true} {
                    talos.sv.expression.member_access <{node_id = 130 : i64, referenced_path = "EnumFixed::e", referenced_symbol = @s1.$root::@s2::@s30.EnumFixed::@s31.e, semantic_type = !talos.enum<"narrow_e", !talos.ranged_packed_array<2 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false, member_name = "e", vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s2::@s5.narrow_e], path = array<i64>}]} {
                      talos.sv.expression.named_value <{node_id = 131 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s50.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 132 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 133 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  talos.sv.expression.named_value <{node_id = 134 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s51.ok, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                  // expected-warning @below {{randomize hard constraints are statically unsatisfiable (z3-}}
                  talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 135 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s46.top::@s47.top::@s48}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 136 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s46.top::@s47.top::@s48::@s50.b, semantic_type = !talos.class_handle<@s1.$root::@s2::@s30.EnumFixed>}> attributes {is_signed = false} {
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
}

