// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 8.7, 9.4.3: a constructor runs the one of its base class first
// although no call names it. So the condition reads `go` itself, also if the
// constructor starts a process with fork ... join_none that constructs another
// object of the base class.
//
//   module m;
//     bit go, dummy;
//     class Base; bit x = go; endclass
//     class D1 extends Base;
//       function new(); fork begin Base b; b = new; end join_none endfunction
//     endclass
//     function automatic bit f(bit d); D1 a; a = new; return a.x || d; endfunction
//     initial wait (f(dummy));
//   endmodule

// CHECK: simulation.observer.bind @{{.+}} values(%[[GO:arg[0-9]+]], %[[DUMMY:arg[0-9]+]], %[[GO]], %[[DUMMY]], %{{[0-9]+}} : {{.+}}, !simulation.managed_watch) captures 2

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "m", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.go <{hierarchical_name = "m.go", lifetime = 1 : i32, name = "go", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.dummy <{hierarchical_name = "m.dummy", lifetime = 1 : i32, name = "dummy", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.type.class_type @s7.Base <{bitstream_width = 1 : i64, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "m.Base", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "Base", node_id = 7 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>, this_variable_path = "m.Base::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s7.Base::@s44.this}> {
          talos.sv.symbol.class_property @s8.x <{hierarchical_name = "m.Base::x", name = "x", node_id = 8 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "m.go", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.go, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.subroutine @s9.randomize <{hierarchical_name = "m.Base::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 10 : i64, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 11 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s10.pre_randomize <{hierarchical_name = "m.Base::pre_randomize", is_builtin, name = "pre_randomize", node_id = 12 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 13 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s11.post_randomize <{hierarchical_name = "m.Base::post_randomize", is_builtin, name = "post_randomize", node_id = 14 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 15 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s12.get_randstate <{hierarchical_name = "m.Base::get_randstate", is_builtin, name = "get_randstate", node_id = 16 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 17 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s13.set_randstate <{hierarchical_name = "m.Base::set_randstate", is_builtin, name = "set_randstate", node_id = 18 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 19 : i64}> {
            }
            talos.sv.symbol.formal_argument @s14.state <{direction = 0 : i32, hierarchical_name = "m.Base::set_randstate.state", name = "state", node_id = 20 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s15.srandom <{hierarchical_name = "m.Base::srandom", is_builtin, name = "srandom", node_id = 21 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 22 : i64}> {
            }
            talos.sv.symbol.formal_argument @s16.seed <{direction = 0 : i32, hierarchical_name = "m.Base::srandom.seed", name = "seed", node_id = 23 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s17.rand_mode <{hierarchical_name = "m.Base::rand_mode", is_builtin, name = "rand_mode", node_id = 24 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 25 : i64}> {
            }
            talos.sv.symbol.formal_argument @s18.on_ff <{direction = 0 : i32, hierarchical_name = "m.Base::rand_mode.on_ff", name = "on_ff", node_id = 26 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s19.constraint_mode <{hierarchical_name = "m.Base::constraint_mode", is_builtin, name = "constraint_mode", node_id = 27 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 28 : i64}> {
            }
            talos.sv.symbol.formal_argument @s20.on_ff <{direction = 0 : i32, hierarchical_name = "m.Base::constraint_mode.on_ff", name = "on_ff", node_id = 29 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s44.this <{hierarchical_name = "m.Base::this", is_compiler_generated, is_const, name = "this", node_id = 86 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>}> {
          }
        }
        talos.sv.type.class_type @s21.D1 <{base_class = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>, bitstream_width = 1 : i64, constructor_path = "m.D1::new", constructor_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new, declared_interfaces = [], generic_parameter_paths = [], generic_parameter_symbols = [], has_base_constructor_call = false, has_cycles = false, hierarchical_name = "m.D1", implemented_interfaces = [], is_abstract = false, is_final = false, is_interface = false, is_uninstantiated = false, name = "D1", node_id = 30 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>, this_variable_path = "m.D1::this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s45.this}> {
          talos.sv.source.class_extends <{base_definition = @s1.$root::@s3.m::@s4.m::@s7.Base, node_id = 31 : i64}> {
          }
          talos.sv.symbol.transparent_member @s22.x <{hierarchical_name = "m.D1::x", name = "x", node_id = 32 : i64}> {
          }
          talos.sv.symbol.subroutine @s23.new <{hierarchical_name = "m.D1::new", is_constructor, name = "new", node_id = 33 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32, this_variable_path = "m.D1::new.this", this_variable_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new::@s26.this}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.block <{block_kind = 3 : i32, node_id = 34 : i64}> {
              talos.sv.statement.block <{block_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new::@s24, node_id = 35 : i64}> {
                talos.sv.statement.list <{node_id = 36 : i64}> {
                  talos.sv.statement.variable_declaration <{node_id = 37 : i64, referenced_path = "m.D1::new.b", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new::@s24::@s25.b}> {
                  }
                  talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
                    talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 39 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>}> attributes {is_signed = false} {
                      talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "m.D1::new.b", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new::@s24::@s25.b, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>}> attributes {is_signed = false} {
                      }
                      talos.sv.expression.new_class <{is_super_class = false, node_id = 41 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>}> attributes {is_signed = false} {
                      }
                    }
                  }
                }
              }
            }
            talos.sv.symbol.statement_block @s24 <{block_kind = 0 : i32, hierarchical_name = "m.D1::new", node_id = 42 : i64}> {
              talos.sv.symbol.variable @s25.b <{hierarchical_name = "m.D1::new.b", name = "b", node_id = 43 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s7.Base>}> {
              }
            }
            talos.sv.symbol.variable @s26.this <{hierarchical_name = "m.D1::new.this", is_compiler_generated, is_const, name = "this", node_id = 44 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> {
            }
          }
          talos.sv.symbol.subroutine @s27.randomize <{hierarchical_name = "m.D1::randomize", is_builtin, is_declared_virtual, is_randomize, is_virtual, name = "randomize", node_id = 45 : i64, override_path = "m.Base::randomize", override_symbol = @s1.$root::@s3.m::@s4.m::@s7.Base::@s9.randomize, semantic_type = !talos.subroutine<() -> !talos.integral<32, true, false, 31 : 0, int>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 46 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s28.pre_randomize <{hierarchical_name = "m.D1::pre_randomize", is_builtin, name = "pre_randomize", node_id = 47 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 48 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s29.post_randomize <{hierarchical_name = "m.D1::post_randomize", is_builtin, name = "post_randomize", node_id = 49 : i64, semantic_type = !talos.subroutine<() -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 50 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s30.get_randstate <{hierarchical_name = "m.D1::get_randstate", is_builtin, name = "get_randstate", node_id = 51 : i64, semantic_type = !talos.subroutine<() -> !talos.string, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 52 : i64}> {
            }
          }
          talos.sv.symbol.subroutine @s31.set_randstate <{hierarchical_name = "m.D1::set_randstate", is_builtin, name = "set_randstate", node_id = 53 : i64, semantic_type = !talos.subroutine<(!talos.string) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 54 : i64}> {
            }
            talos.sv.symbol.formal_argument @s32.state <{direction = 0 : i32, hierarchical_name = "m.D1::set_randstate.state", name = "state", node_id = 55 : i64, semantic_type = !talos.string}> {
            }
          }
          talos.sv.symbol.subroutine @s33.srandom <{hierarchical_name = "m.D1::srandom", is_builtin, name = "srandom", node_id = 56 : i64, semantic_type = !talos.subroutine<(!talos.integral<32, true, false, 31 : 0, int>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 57 : i64}> {
            }
            talos.sv.symbol.formal_argument @s34.seed <{direction = 0 : i32, hierarchical_name = "m.D1::srandom.seed", name = "seed", node_id = 58 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
            }
          }
          talos.sv.symbol.subroutine @s35.rand_mode <{hierarchical_name = "m.D1::rand_mode", is_builtin, name = "rand_mode", node_id = 59 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 60 : i64}> {
            }
            talos.sv.symbol.formal_argument @s36.on_ff <{direction = 0 : i32, hierarchical_name = "m.D1::rand_mode.on_ff", name = "on_ff", node_id = 61 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.subroutine @s37.constraint_mode <{hierarchical_name = "m.D1::constraint_mode", is_builtin, name = "constraint_mode", node_id = 62 : i64, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
            talos.sv.statement.list <{node_id = 63 : i64}> {
            }
            talos.sv.symbol.formal_argument @s38.on_ff <{direction = 0 : i32, hierarchical_name = "m.D1::constraint_mode.on_ff", name = "on_ff", node_id = 64 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
            }
          }
          talos.sv.symbol.variable @s45.this <{hierarchical_name = "m.D1::this", is_compiler_generated, is_const, name = "this", node_id = 87 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> {
          }
        }
        talos.sv.symbol.subroutine @s39.f <{hierarchical_name = "m.f", name = "f", node_id = 65 : i64, return_variable_path = "m.f.f", return_variable_symbol = @s1.$root::@s3.m::@s4.m::@s39.f::@s41.f, semantic_type = !talos.subroutine<(!talos.integral<1, false, false, 0 : 0, bit>) -> !talos.integral<1, false, false, 0 : 0, bit>, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 66 : i64}> {
            talos.sv.statement.variable_declaration <{node_id = 67 : i64, referenced_path = "m.f.a", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s39.f::@s42.a}> {
            }
            talos.sv.statement.expression_statement <{node_id = 68 : i64}> {
              talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 69 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 70 : i64, referenced_path = "m.f.a", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s39.f::@s42.a, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> attributes {is_signed = false} {
                }
                talos.sv.expression.new_class <{is_super_class = false, node_id = 71 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> attributes {is_signed = false} {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "new", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 72 : i64, referenced_path = "m.D1::new", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s21.D1::@s23.new, semantic_type = !talos.void, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
                  }
                }
              }
            }
            talos.sv.statement.return <{node_id = 73 : i64}> {
              talos.sv.expression.binary_op <{node_id = 74 : i64, operator_kind = 20 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                talos.sv.expression.member_access <{node_id = 75 : i64, referenced_path = "m.Base::x", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.Base::@s8.x, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false, member_name = "x"} {
                  talos.sv.expression.named_value <{node_id = 76 : i64, referenced_path = "m.f.a", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s39.f::@s42.a, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.expression.named_value <{node_id = 77 : i64, referenced_path = "m.f.d", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s39.f::@s40.d, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
              }
            }
          }
          talos.sv.symbol.formal_argument @s40.d <{direction = 0 : i32, hierarchical_name = "m.f.d", name = "d", node_id = 78 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
          talos.sv.symbol.variable @s41.f <{hierarchical_name = "m.f.f", is_compiler_generated, name = "f", node_id = 79 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
          }
          talos.sv.symbol.variable @s42.a <{hierarchical_name = "m.f.a", name = "a", node_id = 80 : i64, semantic_type = !talos.class_handle<@s1.$root::@s4.m::@s21.D1>}> {
          }
        }
        talos.sv.symbol.procedural_block @s43 <{hierarchical_name = "m", node_id = 81 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.wait <{node_id = 82 : i64}> {
            talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 83 : i64, referenced_path = "m.f", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s39.f, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 84 : i64, referenced_path = "m.dummy", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.dummy, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              }
            }
            talos.sv.statement.empty <{node_id = 85 : i64}> {
            }
          }
        }
      }
    }
  }
}

