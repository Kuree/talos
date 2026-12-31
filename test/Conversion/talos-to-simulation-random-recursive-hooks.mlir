// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
      talos.sv.type.class_type @s3.leaf <{bitstream_width = 64 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "leaf", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "leaf", node_id = 3 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.leaf>, this_variable_path = "leaf::this", this_variable_symbol = @s1.$root::@s2::@s3.leaf::@s57.this}> {
        talos.sv.symbol.class_property @s4.x <{hierarchical_name = "leaf::x", name = "x", node_id = 4 : i64, rand_mode = 1 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.class_property @s5.calls <{hierarchical_name = "leaf::calls", name = "calls", node_id = 5 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.subroutine @s6.pre_randomize <{hierarchical_name = "leaf::pre_randomize", is_pre_post_randomize, name = "pre_randomize", node_id = 6 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "leaf::pre_randomize.this", this_variable_symbol = @s1.$root::@s2::@s3.leaf::@s6.pre_randomize::@s7.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 7 : i64}> {
            talos.sv.expression.unary_op <{node_id = 8 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "leaf::calls", referenced_symbol = @s1.$root::@s2::@s3.leaf::@s5.calls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s7.this <{hierarchical_name = "leaf::pre_randomize.this", is_compiler_generated, is_const, name = "this", node_id = 10 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.leaf>}> {
          }
        }
        talos.sv.symbol.subroutine @s8.post_randomize <{hierarchical_name = "leaf::post_randomize", is_pre_post_randomize, name = "post_randomize", node_id = 11 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "leaf::post_randomize.this", this_variable_symbol = @s1.$root::@s2::@s3.leaf::@s8.post_randomize::@s9.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 12 : i64}> {
            talos.sv.expression.unary_op <{node_id = 13 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "leaf::calls", referenced_symbol = @s1.$root::@s2::@s3.leaf::@s5.calls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s9.this <{hierarchical_name = "leaf::post_randomize.this", is_compiler_generated, is_const, name = "this", node_id = 15 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.leaf>}> {
          }
        }
        talos.sv.symbol.subroutine @s10.randomize <{hierarchical_name = "leaf::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 16 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 17 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s11.get_randstate <{hierarchical_name = "leaf::get_randstate", is_builtin, name = "get_randstate", node_id = 18 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 19 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s12.set_randstate <{hierarchical_name = "leaf::set_randstate", is_builtin, name = "set_randstate", node_id = 20 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 21 : i64}> {
          }
          talos.sv.symbol.formal_argument @s13.state <{direction = 0 : i32, hierarchical_name = "leaf::set_randstate.state", name = "state", node_id = 22 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s14.srandom <{hierarchical_name = "leaf::srandom", is_builtin, name = "srandom", node_id = 23 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 24 : i64}> {
          }
          talos.sv.symbol.formal_argument @s15.seed <{direction = 0 : i32, hierarchical_name = "leaf::srandom.seed", name = "seed", node_id = 25 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s16.rand_mode <{hierarchical_name = "leaf::rand_mode", is_builtin, name = "rand_mode", node_id = 26 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 27 : i64}> {
          }
          talos.sv.symbol.formal_argument @s17.on_ff <{direction = 0 : i32, hierarchical_name = "leaf::rand_mode.on_ff", name = "on_ff", node_id = 28 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s18.constraint_mode <{hierarchical_name = "leaf::constraint_mode", is_builtin, name = "constraint_mode", node_id = 29 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 30 : i64}> {
          }
          talos.sv.symbol.formal_argument @s19.on_ff <{direction = 0 : i32, hierarchical_name = "leaf::constraint_mode.on_ff", name = "on_ff", node_id = 31 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s57.this <{hierarchical_name = "leaf::this", is_compiler_generated, is_const, name = "this", node_id = 92 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.leaf>}> {
        }
      }
      talos.sv.type.class_type @s20.middle <{bitstream_width = 96 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "middle", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "middle", node_id = 32 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.middle>, this_variable_path = "middle::this", this_variable_symbol = @s1.$root::@s2::@s20.middle::@s56.this}> {
        talos.sv.symbol.class_property @s21.child <{hierarchical_name = "middle::child", name = "child", node_id = 33 : i64, rand_mode = 1 : i32, semantic_type = !talos.class_handle<@s1.$root::@s2::@s3.leaf>}> {
        }
        talos.sv.symbol.class_property @s22.calls <{hierarchical_name = "middle::calls", name = "calls", node_id = 34 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
        }
        talos.sv.symbol.subroutine @s23.pre_randomize <{hierarchical_name = "middle::pre_randomize", is_pre_post_randomize, name = "pre_randomize", node_id = 35 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "middle::pre_randomize.this", this_variable_symbol = @s1.$root::@s2::@s20.middle::@s23.pre_randomize::@s24.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 36 : i64}> {
            talos.sv.expression.unary_op <{node_id = 37 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "middle::calls", referenced_symbol = @s1.$root::@s2::@s20.middle::@s22.calls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s24.this <{hierarchical_name = "middle::pre_randomize.this", is_compiler_generated, is_const, name = "this", node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.middle>}> {
          }
        }
        talos.sv.symbol.subroutine @s25.post_randomize <{hierarchical_name = "middle::post_randomize", is_pre_post_randomize, name = "post_randomize", node_id = 40 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "middle::post_randomize.this", this_variable_symbol = @s1.$root::@s2::@s20.middle::@s25.post_randomize::@s26.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 41 : i64}> {
            talos.sv.expression.unary_op <{node_id = 42 : i64, operator_kind = 12 : i32, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "middle::calls", referenced_symbol = @s1.$root::@s2::@s20.middle::@s22.calls, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
            }
          }
          talos.sv.symbol.variable @s26.this <{hierarchical_name = "middle::post_randomize.this", is_compiler_generated, is_const, name = "this", node_id = 44 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.middle>}> {
          }
        }
        talos.sv.symbol.subroutine @s27.randomize <{hierarchical_name = "middle::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 45 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 46 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s28.get_randstate <{hierarchical_name = "middle::get_randstate", is_builtin, name = "get_randstate", node_id = 47 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 48 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s29.set_randstate <{hierarchical_name = "middle::set_randstate", is_builtin, name = "set_randstate", node_id = 49 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 50 : i64}> {
          }
          talos.sv.symbol.formal_argument @s30.state <{direction = 0 : i32, hierarchical_name = "middle::set_randstate.state", name = "state", node_id = 51 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s31.srandom <{hierarchical_name = "middle::srandom", is_builtin, name = "srandom", node_id = 52 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 53 : i64}> {
          }
          talos.sv.symbol.formal_argument @s32.seed <{direction = 0 : i32, hierarchical_name = "middle::srandom.seed", name = "seed", node_id = 54 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s33.rand_mode <{hierarchical_name = "middle::rand_mode", is_builtin, name = "rand_mode", node_id = 55 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 56 : i64}> {
          }
          talos.sv.symbol.formal_argument @s34.on_ff <{direction = 0 : i32, hierarchical_name = "middle::rand_mode.on_ff", name = "on_ff", node_id = 57 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s35.constraint_mode <{hierarchical_name = "middle::constraint_mode", is_builtin, name = "constraint_mode", node_id = 58 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 59 : i64}> {
          }
          talos.sv.symbol.formal_argument @s36.on_ff <{direction = 0 : i32, hierarchical_name = "middle::constraint_mode.on_ff", name = "on_ff", node_id = 60 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s56.this <{hierarchical_name = "middle::this", is_compiler_generated, is_const, name = "this", node_id = 91 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.middle>}> {
        }
      }
      talos.sv.type.class_type @s37.root <{bitstream_width = 96 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "root", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "root", node_id = 61 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s37.root>, this_variable_path = "root::this", this_variable_symbol = @s1.$root::@s2::@s37.root::@s55.this}> {
        talos.sv.symbol.class_property @s38.branch <{hierarchical_name = "root::branch", name = "branch", node_id = 62 : i64, rand_mode = 1 : i32, semantic_type = !talos.class_handle<@s1.$root::@s2::@s20.middle>}> {
        }
        talos.sv.symbol.subroutine @s39.randomize <{hierarchical_name = "root::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 63 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 64 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s40.pre_randomize <{hierarchical_name = "root::pre_randomize", is_builtin, name = "pre_randomize", node_id = 65 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 66 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s41.post_randomize <{hierarchical_name = "root::post_randomize", is_builtin, name = "post_randomize", node_id = 67 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 68 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s42.get_randstate <{hierarchical_name = "root::get_randstate", is_builtin, name = "get_randstate", node_id = 69 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 70 : i64}> {
          }
        }
        talos.sv.symbol.subroutine @s43.set_randstate <{hierarchical_name = "root::set_randstate", is_builtin, name = "set_randstate", node_id = 71 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 72 : i64}> {
          }
          talos.sv.symbol.formal_argument @s44.state <{direction = 0 : i32, hierarchical_name = "root::set_randstate.state", name = "state", node_id = 73 : i64, semantic_type = !talos.string}> {
          }
        }
        talos.sv.symbol.subroutine @s45.srandom <{hierarchical_name = "root::srandom", is_builtin, name = "srandom", node_id = 74 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 75 : i64}> {
          }
          talos.sv.symbol.formal_argument @s46.seed <{direction = 0 : i32, hierarchical_name = "root::srandom.seed", name = "seed", node_id = 76 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          }
        }
        talos.sv.symbol.subroutine @s47.rand_mode <{hierarchical_name = "root::rand_mode", is_builtin, name = "rand_mode", node_id = 77 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 78 : i64}> {
          }
          talos.sv.symbol.formal_argument @s48.on_ff <{direction = 0 : i32, hierarchical_name = "root::rand_mode.on_ff", name = "on_ff", node_id = 79 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.subroutine @s49.constraint_mode <{hierarchical_name = "root::constraint_mode", is_builtin, name = "constraint_mode", node_id = 80 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 81 : i64}> {
          }
          talos.sv.symbol.formal_argument @s50.on_ff <{direction = 0 : i32, hierarchical_name = "root::constraint_mode.on_ff", name = "on_ff", node_id = 82 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
        }
        talos.sv.symbol.variable @s55.this <{hierarchical_name = "root::this", is_compiler_generated, is_const, name = "this", node_id = 90 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s37.root>}> {
        }
      }
    }
    talos.sv.symbol.instance @s51.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 83 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s52.top <{hierarchical_name = "top", name = "top", node_id = 84 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s53.value <{hierarchical_name = "top.value", lifetime = 1 : i32, name = "value", node_id = 85 : i64, semantic_type = !talos.class_handle<@s1.$root::@s2::@s37.root>}> {
        }
        talos.sv.symbol.procedural_block @s54 <{hierarchical_name = "top", node_id = 86 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 87 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "randomize", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 88 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s51.top::@s52.top}> attributes {is_signed = true} {
              talos.sv.expression.named_value <{node_id = 89 : i64, referenced_path = "top.value", referenced_symbol = @s1.$root::@s51.top::@s52.top::@s53.value, semantic_type = !talos.class_handle<@s1.$root::@s2::@s37.root>}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// IEEE 1800-2023 18.6.2 invokes hooks on every enabled random object.
// Descendant hooks are guarded by every ancestor's rand_mode and null state;
// pre hooks run before sampling and post hooks run only on the success path.
// CHECK-DAG: simulation.func private @[[LEAF_PRE:unit_[0-9]+]]{{.*}}simulation.hierarchical_name = "leaf::pre_randomize"
// CHECK-DAG: simulation.func private @[[LEAF_POST:unit_[0-9]+]]{{.*}}simulation.hierarchical_name = "leaf::post_randomize"
// CHECK-DAG: simulation.func private @[[MIDDLE_PRE:unit_[0-9]+]]{{.*}}simulation.hierarchical_name = "middle::pre_randomize"
// CHECK-DAG: simulation.func private @[[MIDDLE_POST:unit_[0-9]+]]{{.*}}simulation.hierarchical_name = "middle::post_randomize"
// CHECK-LABEL: simulation.func private @{{unit_[0-9]+}}{{.*}}simulation.hierarchical_name = "top"
// CHECK: %[[STATE:.*]] = simulation.class.field_ref {{.*}}[@__talos_class_s37_root_field___talos_rng_state]
// CHECK: %[[MODE:.*]] = simulation.class.field_ref {{.*}}[@__talos_class_s37_root_field___talos_rand_mode]
// CHECK: %[[MIDDLE_REF:.*]] = simulation.class.field_ref {{.*}}[@__talos_class_s37_root_field_0]
// CHECK: simulation.managed.load %[[MIDDLE_REF]]
// CHECK: simulation.managed.is_null
// CHECK: simulation.managed.load %[[MODE]]
// CHECK: arith.cmpi eq
// CHECK: cf.cond_br {{.*}}, ^[[CALL_MIDDLE:bb[0-9]+]], ^[[VISIT_LEAF:bb[0-9]+]](
// CHECK: ^[[VISIT_LEAF]](
// CHECK: simulation.managed.load %[[MIDDLE_REF]]
// CHECK: ^[[CALL_MIDDLE]]:
// CHECK-NEXT: simulation.class.direct_call @[[MIDDLE_PRE]]
// CHECK: ^{{bb[0-9]+}}(%[[OWNER:.*]]: {{.*}}, %[[LEAF:.*]]: {{.*}}, %{{.*}}: i1):
// CHECK: simulation.managed.load %[[MODE]]
// CHECK: simulation.managed.load %[[MODE]]
// CHECK: simulation.managed.load %[[STATE]]
// CHECK: simulation.class.field_ref %[[OWNER]][@__talos_class_s20_middle_field___talos_rand_mode]
// CHECK: simulation.class.direct_call @[[LEAF_PRE]] %[[LEAF]]
// The post hooks take the objects after the pre hooks and the modes at the end.
// CHECK: ^{{bb[0-9]+}}(%[[OWNER:.*]]: {{.*}}, %[[LEAF:.*]]: {{.*}}, %{{.*}}: i1):
// CHECK: simulation.class.field_ref {{.*}}[@__talos_class_s3_leaf_field_0]
// CHECK: simulation.managed.load %[[MODE]]
// CHECK: simulation.managed.load %[[MODE]]
// CHECK: simulation.class.direct_call @[[MIDDLE_POST]]
// CHECK: simulation.class.field_ref %[[OWNER]][@__talos_class_s20_middle_field___talos_rand_mode]
// CHECK: simulation.class.direct_call @[[LEAF_POST]] %[[LEAF]]
